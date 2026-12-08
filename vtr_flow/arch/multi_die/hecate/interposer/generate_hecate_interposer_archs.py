#!/usr/bin/python3

"""Generate Hecate interposer architecture variants (fixed-length and
variable-length) from the base Hecate architectures:
  - 'hecate_25d_L18_int_10um_bump_unidir_fanin_32.xml' (2 dies, 1 cut)
  - 'hecate_25d_L18_int_10um_bump_unidir_1x4_fanin_32.xml' (1x4 dies, 3 cuts)
  - 'hecate_25d_L18_int_10um_bump_unidir_2x2_fanin_32.xml' (2x2 dies, 2 cuts)
"""

import copy
import json
import os
import re
from typing import Any, List, Mapping, NamedTuple, Optional, Sequence, Tuple
from lxml import etree

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))

# pylint: disable=c-extension-no-member

VALID_DIRECTIONALITIES = ("unidir", "bidir")

# Scatter-gather pattern -> (sg_link prefix, offset attribute, offset sign).
SG_PATTERN_DIRECTIONS = {
    "interposer_sg_downward": ("DOWN", "y_offset", -1),
    "interposer_sg_upward": ("UP", "y_offset", 1),
    "interposer_sg_leftward": ("LEFT", "x_offset", -1),
    "interposer_sg_rightward": ("RIGHT", "x_offset", 1),
}

HORZ_CUT_DIRECTIONS = (
    ("interposer_sg_upward", "UP", 1),
    ("interposer_sg_downward", "DOWN", -1),
)
VERT_CUT_DIRECTIONS = (
    ("interposer_sg_rightward", "RIGHT", 1),
    ("interposer_sg_leftward", "LEFT", -1),
)

DIE_TOPOLOGY_CUTS = {
    "": (("y", "H / 2 - 1", HORZ_CUT_DIRECTIONS),),
    "1x4": (
        ("y", "H / 4 - 1", HORZ_CUT_DIRECTIONS),
        ("y", "H / 2 - 1", HORZ_CUT_DIRECTIONS),
        ("y", "(3 * H) / 4 - 1", HORZ_CUT_DIRECTIONS),
    ),
    "2x2": (
        ("y", "H / 2 - 1", HORZ_CUT_DIRECTIONS),
        ("x", "W / 2 - 1", VERT_CUT_DIRECTIONS),
    ),
}


class DieConfig(NamedTuple):
    """Template XML and cut settings for one die configuration.

    Attributes:
        template: Path to the base XML template or an already-parsed lxml tree.
        name_tag: Die-grid tag for filenames/dirs (``""``, ``"1x4"``, ``"2x2"``).
        segmented_cuts: Whether orthogonal cuts intersect and must vary wire
            density along each cut. When ``False`` (2-die, 1x4), each
            ``<interdie_wire>`` applies uniformly along the cut with ``num``
            wires per direction per tile. When ``True`` (2x2), each wire is
            split into five ``along_start``/``along_end``/``along_incr`` ranges
            so tiles in the crossing cut's overlap band receive half of ``num``
            from each cut, keeping total scatter-gather endpoints per tile at
            ``2 * num`` instead of doubling to ``4 * num``.
    """

    template: Any
    name_tag: str = ""
    segmented_cuts: bool = False


class InterposerArchSpec(NamedTuple):
    """Architecture-family filename prefix and bump-pitch wire counts.

    Attributes:
        arch_prefix: Filename prefix (e.g. ``"hecate_25d"``).
        bump_pitch_to_num: Bump pitch -> ``interdie_wire/@num`` per tile.
        delay_pitch_aliases: Optional bump-pitch -> JSON delay-key alias map
            (e.g. ``{"25um": "10um"}``).
    """

    arch_prefix: str
    bump_pitch_to_num: Mapping[str, str]
    delay_pitch_aliases: Optional[Mapping[str, str]] = None


# ---------------------------------------------------------------------------
# Loading and template preparation
# ---------------------------------------------------------------------------


def load_template_tree(template_path: str) -> Any:
    """Parse an architecture XML template while preserving comments."""
    if not os.path.exists(template_path):
        raise FileNotFoundError(f"Template '{template_path}' not found.")
    return etree.parse(template_path, etree.XMLParser(remove_comments=False))


def _load_inputs(json_file: str, template: Any) -> Tuple[Mapping[str, Any], Any]:
    base_tree = (
        load_template_tree(os.fspath(template))
        if isinstance(template, (str, os.PathLike))
        else template
    )
    if not os.path.exists(json_file):
        raise FileNotFoundError(f"JSON file '{json_file}' not found.")
    with open(json_file, mode="r", encoding="utf-8") as f:
        return json.load(f), base_tree


def _parse_length(wire_name: str) -> int:
    match = re.search(r"\d+", wire_name)
    if not match or int(match.group()) < 2:
        raise ValueError(f"Invalid interposer wire length in '{wire_name}'.")
    return int(match.group())


def _first(root: Any, xpath: str) -> Any:
    nodes = root.xpath(xpath)
    if not nodes:
        raise ValueError(f"Missing required XML element matching '{xpath}'.")
    return nodes[0]


def _build_sg_pattern(
    pattern_name: str, wire_segments: Sequence[Tuple[str, int]], side: str
) -> Any:
    sg = etree.Element("sg_pattern", {"name": pattern_name, "type": "unidir"})
    gather_wc = etree.SubElement(
        etree.SubElement(sg, "gather"), "wireconn", {"num_conns": "32", "side": side}
    )
    scatter_wc = etree.SubElement(
        etree.SubElement(sg, "scatter"), "wireconn", {"num_conns": "32", "side": side}
    )
    for seg_name, seg_len in wire_segments:
        pts = ", ".join(str(i) for i in range(seg_len))
        etree.SubElement(gather_wc, "from", {"type": seg_name, "switchpoint": pts})
        etree.SubElement(scatter_wc, "to", {"type": seg_name, "switchpoint": "0"})
    etree.SubElement(sg, "sg_link_list")
    return sg


def prepare_interposer_template(
    base_tree: Any,
    die_topology: str,
    wire_segments: Sequence[Tuple[str, int]],
    side: str = "rltb",
) -> Any:
    """Return a copy of ``base_tree`` configured as an interposer template.

    Sets ``<interposer_cut>`` tags on ``<auto_layout>`` for ``die_topology``,
    clears cuts on ``<fixed_layout>`` tags, removes legacy ``*_interposer``
    switches/segments, and builds ``<scatter_gather_list>`` connecting to
    ``wire_segments`` (all switchpoints for gather, switchpoint ``0`` for scatter).
    """
    if die_topology not in DIE_TOPOLOGY_CUTS:
        raise ValueError(
            f"Invalid die_topology '{die_topology}'; expected one of {tuple(DIE_TOPOLOGY_CUTS)}."
        )

    tree = copy.deepcopy(base_tree)
    root = tree.getroot()
    auto_layout = _first(root, ".//layout/auto_layout")

    for old in root.xpath(
        ".//layout/*/interposer_cut"
        " | .//switchlist/switch[contains(@name, '_interposer')]"
        " | .//segmentlist/segment[contains(@name, '_interposer')]"
        " | ./scatter_gather_list"
    ):
        old.getparent().remove(old)

    needed_patterns: List[str] = []
    for axis_attr, loc_expr, cut_directions in DIE_TOPOLOGY_CUTS[die_topology]:
        etree.SubElement(auto_layout, "interposer_cut", {axis_attr: loc_expr})
        for sg_name, _, _ in cut_directions:
            if sg_name not in needed_patterns:
                needed_patterns.append(sg_name)

    sgl = etree.SubElement(root, "scatter_gather_list")
    for pattern_name in needed_patterns:
        sgl.append(_build_sg_pattern(pattern_name, wire_segments, side))
    etree.indent(sgl, space="  ", level=1)
    return tree


# ---------------------------------------------------------------------------
# XML section builders (shared by fixed-length and variable-length)
# ---------------------------------------------------------------------------


def _offset_expr(base: str, delta: int) -> str:
    return base if delta == 0 else f"{base} {'+' if delta > 0 else '-'} {abs(delta)}"


def _compute_segmented_ranges(
    dim: str, band_len: int, num: int, sign: int
) -> List[Tuple[str, str, Optional[str], int]]:
    """Compute five ``(start, end, incr, num)`` ranges along an intersecting cut.

    Splits a cut around the crossing cut at ``mid = dim / 2 - 1``:
      1. ``[0, mid - band_len]``: ``num`` at every tile.
      2. ``[mid - band_len + 1, mid + band_len - 1]`` (step 2): half of ``num``.
      3. ``[mid - band_len + 2, mid + band_len - 1]`` (step 2): other half.
      4. ``mid`` only: tops up to ``num`` (crossing cut's band excludes ``mid``).
      5. ``[mid + band_len, dim - 1]``: ``num`` at every tile.
    """
    half_hi, half_lo = (num + 1) // 2, num // 2
    num_2, num_3 = (half_hi, half_lo) if sign > 0 else (half_lo, half_hi)
    half, mid = f"{dim} / 2", -1
    num_at_mid = num_2 if (band_len - 1) % 2 == 0 else num_3
    band_end = _offset_expr(half, mid + band_len - 1)

    ranges = [
        ("0", _offset_expr(half, mid - band_len), None, num),
        (_offset_expr(half, mid - band_len + 1), band_end, "2", num_2),
        (_offset_expr(half, mid - band_len + 2), band_end, "2", num_3),
        (_offset_expr(half, mid), _offset_expr(half, mid), None, num - num_at_mid),
        (_offset_expr(half, mid + band_len), f"{dim} - 1", None, num),
    ]
    return [r for r in ranges if r[3] > 0]


def _wire_spec(prefix: str, sign: int, length: int, centered: bool) -> Tuple[str, int, int]:
    """Return ``(sg_link, offset_start, offset_end)`` for one wire direction/length."""
    if centered:
        off = -sign * (length // 2)
        return f"sg_{prefix}_L{length}", off, off
    off_start, off_end = (-(length - 1), -1) if sign > 0 else (1, length - 1)
    return f"sg_{prefix}", off_start, off_end


def _emit_wire_tag(
    cut: Any, sg_name: str, spec: Tuple[str, int, int], wire_num: int, along: Any = None
) -> None:
    attrs = {
        "sg_name": sg_name,
        "sg_link": spec[0],
        "offset_start": str(spec[1]),
        "offset_end": str(spec[2]),
        "offset_increment": "1",
        "num": str(wire_num),
    }
    if along is not None:
        attrs["along_start"], attrs["along_end"] = along[0], along[1]
        if along[2] is not None:
            attrs["along_incr"] = along[2]
    etree.SubElement(cut, "interdie_wire", attrs)


def _populate_cut(
    cut: Any, lengths: Sequence[int], num: int, segmented_cuts: bool, centered: bool
) -> None:
    """Replace ``<interdie_wire>`` children of one ``<interposer_cut>``."""
    for wire in cut.findall("interdie_wire"):
        cut.remove(wire)

    is_horz = cut.get("y") is not None
    directions = HORZ_CUT_DIRECTIONS if is_horz else VERT_CUT_DIRECTIONS

    if segmented_cuts:
        band_len = (max(lengths) // 2 + 1) if centered else lengths[0]
        for sg_name, prefix, sign in directions:
            ranges = _compute_segmented_ranges("W" if is_horz else "H", band_len, num, sign)
            for length in lengths:
                for rng in ranges:
                    _emit_wire_tag(
                        cut, sg_name, _wire_spec(prefix, sign, length, centered), rng[3], rng[:3]
                    )
    else:
        for length in lengths:
            for sg_name, prefix, sign in directions:
                _emit_wire_tag(cut, sg_name, _wire_spec(prefix, sign, length, centered), num)
    etree.indent(cut, space="  ", level=2)


def _configure_cuts(
    root: Any, lengths: Sequence[int], num: str, segmented_cuts: bool, centered: bool
) -> None:
    """Populate ``<interdie_wire>`` tags under every ``<auto_layout>/<interposer_cut>``."""
    cuts = root.xpath(".//layout/auto_layout/interposer_cut")
    if not cuts:
        raise ValueError("No <interposer_cut> tags found under <auto_layout>.")
    for cut in cuts:
        _populate_cut(cut, lengths, int(num), segmented_cuts, centered)


def _configure_switches(
    root: Any,
    switch_delays: Sequence[Tuple[str, Sequence[float]]],
    directionality: str,
    fan_in_values: Sequence[str],
) -> None:
    """Replace ``int_driver`` switches in ``<switchlist>`` with ``switch_delays``."""
    switchlist = _first(root, ".//switchlist")
    for switch in switchlist.xpath("./switch[contains(@name, 'int_driver')]"):
        switchlist.remove(switch)

    for switch_name, delays in switch_delays:
        if len(delays) != len(fan_in_values):
            raise ValueError(
                f"Expected {len(fan_in_values)} delays for '{switch_name}', got {len(delays)}."
            )
        switch = etree.SubElement(
            switchlist,
            "switch",
            {
                "type": "mux",
                "name": switch_name,
                "R": "0.0",
                "Cout": "0.0",
                "Cin": "0.0",
                "mux_trans_size": "0",
                "buf_size": "0",
            },
        )
        for fan_in, delay in zip(fan_in_values, delays):
            num_inputs = str(int(fan_in) * 2) if directionality == "bidir" else fan_in
            etree.SubElement(switch, "Tdel", {"num_inputs": num_inputs, "delay": f"{delay}e-12"})
    etree.indent(switchlist, space="  ", level=1)


def _configure_segments(root: Any, seg_specs: Sequence[Tuple[str, int, str]]) -> None:
    """Replace ``int_wire*`` segments in ``<segmentlist>`` with ``seg_specs``."""
    segmentlist = _first(root, ".//segmentlist")
    for seg in segmentlist.xpath("./segment[starts-with(@name, 'int_wire')]"):
        segmentlist.remove(seg)

    for seg_name, length, mux_name in seg_specs:
        seg = etree.SubElement(
            segmentlist,
            "segment",
            {
                "name": seg_name,
                "freq": "0",
                "length": str(length),
                "type": "unidir",
                "Rmetal": "0.0",
                "Cmetal": "0.0",
            },
        )
        etree.SubElement(seg, "mux", {"name": mux_name})
        etree.SubElement(seg, "sb", {"type": "pattern"}).text = " ".join(["0"] * (length + 1))
        etree.SubElement(seg, "cb", {"type": "pattern"}).text = " ".join(["0"] * length)
    etree.indent(segmentlist, space="  ", level=1)


def _configure_scatter_gather(
    root: Any, links: Sequence[Tuple[str, int, str]], fan_in: str, directionality: str
) -> None:
    """Update interposer ``sg_pattern`` tags with ``links`` = ``(suffix, length, seg_type)``."""
    matched = False
    for sg_name, (prefix, offset_attr, sign) in SG_PATTERN_DIRECTIONS.items():
        patterns = root.xpath(f".//scatter_gather_list/sg_pattern[@name='{sg_name}']")
        if not patterns:
            continue
        matched = True
        patterns[0].set("type", directionality)
        _first(patterns[0], "./gather/wireconn").set("num_conns", fan_in)
        _first(patterns[0], "./scatter/wireconn").set("num_conns", fan_in)

        sg_link_list = _first(patterns[0], "./sg_link_list")
        for old_link in sg_link_list.findall("sg_link"):
            sg_link_list.remove(old_link)
        for suffix, length, seg_type in links:
            etree.SubElement(
                sg_link_list,
                "sg_link",
                {
                    "name": f"sg_{prefix}{suffix}",
                    offset_attr: str(sign * length),
                    "seg_type": seg_type,
                },
            )
    if not matched:
        raise ValueError("No interposer <sg_pattern> tags found in template XML.")


def _write_fanin_variants(
    group_tree: Any,
    links: Sequence[Tuple[str, int, str]],
    fan_in_values: Sequence[str],
    directionality: str,
    path_prefix: str,
) -> None:
    """Emit one XML per fan-in value from a pre-configured ``group_tree``."""
    for fan_in in fan_in_values:
        xml_tree = copy.deepcopy(group_tree)
        _configure_scatter_gather(xml_tree.getroot(), links, fan_in, directionality)
        etree.indent(_first(xml_tree.getroot(), ".//scatter_gather_list"), space="  ", level=1)
        out_path = f"{path_prefix}_fanin_{fan_in}.xml"
        xml_tree.write(out_path, encoding="UTF-8", xml_declaration=True, pretty_print=True)
        print(f"Generated: {out_path}")


# ---------------------------------------------------------------------------
# Public generation entry points
# ---------------------------------------------------------------------------


def _emit_fixed_variant(
    base_tree: Any,
    die_config: DieConfig,
    arch_spec: InterposerArchSpec,
    output_dir: str,
    params: Tuple[str, Sequence[float], str, str, Sequence[str]],
) -> None:
    """Build shared switch/segment/cut state for one fixed-length variant and write fan-ins."""
    wire_name, delays, pitch, directionality, fan_ins = params
    length = _parse_length(wire_name)
    mux_name = f"{wire_name}_int_driver_{pitch}_bump_{directionality}"
    tag = f"_{die_config.name_tag}" if die_config.name_tag else ""

    group_tree = copy.deepcopy(base_tree)
    _configure_switches(group_tree.getroot(), [(mux_name, delays)], directionality, fan_ins)
    _configure_segments(group_tree.getroot(), [("int_wire", length, mux_name)])
    _configure_cuts(
        group_tree.getroot(),
        [length],
        arch_spec.bump_pitch_to_num[pitch],
        die_config.segmented_cuts,
        False,
    )

    prefix = os.path.join(
        output_dir, f"{arch_spec.arch_prefix}_{wire_name}_int_{pitch}_bump_{directionality}{tag}"
    )
    _write_fanin_variants(group_tree, [("", length, "int_wire")], fan_ins, directionality, prefix)


def generate_fixed_interposer_archs(
    json_file: str,
    die_config: DieConfig,
    arch_spec: InterposerArchSpec,
    output_dir: str,
) -> None:
    """Generate fixed-length 2.5D interposer architecture XML variants."""
    data, base_tree = _load_inputs(json_file, die_config.template)
    aliases = arch_spec.delay_pitch_aliases or {}
    os.makedirs(output_dir, exist_ok=True)

    for wire_name, wire_data in data["arches"].items():
        for pitch in arch_spec.bump_pitch_to_num:
            delay_pitch = aliases.get(pitch, pitch)
            for directionality in VALID_DIRECTIONALITIES:
                _emit_fixed_variant(
                    base_tree,
                    die_config,
                    arch_spec,
                    output_dir,
                    (
                        wire_name,
                        wire_data[delay_pitch][directionality],
                        pitch,
                        directionality,
                        data["fan_in_values"],
                    ),
                )


def _emit_varlen_variant(
    base_tree: Any,
    die_config: DieConfig,
    arch_spec: InterposerArchSpec,
    output_dir: str,
    params: Tuple[str, Mapping[str, Any], str, str, Sequence[str]],
) -> None:
    """Build shared switch/segment/cut state for one variable-length group and write fan-ins."""
    max_length, layers, pitch, directionality, fan_ins = params
    delay_pitch = (arch_spec.delay_pitch_aliases or {}).get(pitch, pitch)
    length_delays = [
        (_parse_length(k), d[delay_pitch][directionality]) for k, d in layers.items()
    ]
    lengths = [length for length, _ in length_delays]
    if any(length % 2 != 0 for length in lengths):
        raise ValueError(f"Variable-length wires must be even (got {lengths}).")

    group_tree = copy.deepcopy(base_tree)
    _configure_cuts(
        group_tree.getroot(),
        lengths,
        arch_spec.bump_pitch_to_num[pitch],
        die_config.segmented_cuts,
        True,
    )
    _configure_switches(
        group_tree.getroot(),
        [(f"L{l}_int_driver_{pitch}_bump", d) for l, d in length_delays],
        directionality,
        fan_ins,
    )
    _configure_segments(
        group_tree.getroot(),
        [(f"int_wire_L{l}", l, f"L{l}_int_driver_{pitch}_bump") for l in lengths],
    )

    tag = f"_{die_config.name_tag}" if die_config.name_tag else ""
    _write_fanin_variants(
        group_tree,
        [(f"_L{l}", l, f"int_wire_L{l}") for l in lengths],
        fan_ins,
        directionality,
        os.path.join(
            output_dir, f"{arch_spec.arch_prefix}_{max_length}_{directionality}_{pitch}{tag}"
        ),
    )


def generate_varlen_interposer_archs(
    json_file: str,
    die_config: DieConfig,
    arch_spec: InterposerArchSpec,
    output_dir: str,
) -> None:
    """Generate variable-length 2.5D interposer architecture XML variants."""
    data, base_tree = _load_inputs(json_file, die_config.template)
    os.makedirs(output_dir, exist_ok=True)

    for max_length, layers in data["arches"].items():
        for directionality in VALID_DIRECTIONALITIES:
            for pitch in arch_spec.bump_pitch_to_num:
                _emit_varlen_variant(
                    base_tree,
                    die_config,
                    arch_spec,
                    output_dir,
                    (max_length, layers, pitch, directionality, data["fan_in_values"]),
                )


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

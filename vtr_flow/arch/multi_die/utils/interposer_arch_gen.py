"""Common generator for 2.5D interposer FPGA architecture variants.

Shared by the Hecate and Titan (Stratix IV / Stratix 10) interposer scripts to
emit fixed-length and variable-length variants across 2-die, 1x4, and 2x2 die
configurations on ``auto_layout``.
"""

import argparse
import copy
import json
import os
import re
from typing import Any, List, Mapping, NamedTuple, Optional, Sequence, Tuple, Union
from lxml import etree

# pylint: disable=c-extension-no-member

VALID_DIRECTIONALITIES = ("unidir", "bidir")
VALID_LENGTH_TYPES = ("fixedlen", "varlen")

# Command-line die configuration -> die-grid tag used in filenames and directories.
DIE_CONFIG_TAGS = {"2x1": "", "4x1": "1x4", "2x2": "2x2"}

# Bump pitch whose delays are used when the wire count is set directly.
FIXED_NUM_BUMP_PITCH = "10um"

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
            split into ``along_start``/``along_end``/``along_incr`` ranges so
            tiles in the crossing cut's overlap band receive half of ``num``
            from each cut, keeping total scatter-gather endpoints per tile at
            ``2 * num`` instead of doubling to ``4 * num``.
    """

    template: Any
    name_tag: str = ""
    segmented_cuts: bool = False


class InterposerArchSpec(NamedTuple):
    """Architecture-family filename prefix and bump-pitch wire counts.

    Attributes:
        arch_prefix: Filename prefix (e.g. ``"hecate_25d"``, ``"stratixiv_25d"``).
        bump_pitch_to_num: Bump pitch -> ``interdie_wire/@num`` per tile.
        delay_pitch_aliases: Optional bump-pitch -> JSON delay-key alias map
            (e.g. ``{"25um": "10um"}``).
    """

    arch_prefix: str
    bump_pitch_to_num: Mapping[str, str]
    delay_pitch_aliases: Optional[Mapping[str, str]] = None


class BumpConfig(NamedTuple):
    """One (bump pitch, wire count) point of the sweep.

    Attributes:
        pitch: Bump pitch (selects the driver delays).
        num: ``interdie_wire/@num`` per tile.
        name_tag: Filename tag, empty when ``num`` is set by ``pitch``.
    """

    pitch: str
    num: int
    name_tag: str = ""


class SweepOptions(NamedTuple):
    """User-fixed sweep parameters; every parameter left as ``None`` is swept.

    ``num`` and ``bump_pitch`` are mutually exclusive: a bump pitch implies its own wire
    count, while a fixed ``num`` uses the ``FIXED_NUM_BUMP_PITCH`` delays. When neither is
    fixed the bump pitches of the architecture family are swept. When neither
    ``scatter_size`` nor ``gather_size`` is fixed they are swept together (equal sizes).
    """

    length_type: Optional[str] = None
    directionality: Optional[str] = None
    dies: Optional[str] = None
    num: Optional[int] = None
    bump_pitch: Optional[str] = None
    length: Optional[int] = None
    scatter_size: Optional[int] = None
    gather_size: Optional[int] = None

    def length_types(self) -> Sequence[str]:
        """Return the wire length types (``fixedlen``/``varlen``) to generate."""
        return (self.length_type,) if self.length_type else VALID_LENGTH_TYPES

    def directionalities(self) -> Sequence[str]:
        """Return the directionalities to generate."""
        return (self.directionality,) if self.directionality else VALID_DIRECTIONALITIES

    def die_tags(self) -> Sequence[str]:
        """Return the die-grid tags (see ``DIE_CONFIG_TAGS``) to generate."""
        return (DIE_CONFIG_TAGS[self.dies],) if self.dies else tuple(DIE_CONFIG_TAGS.values())

    def bump_configs(self, arch_spec: InterposerArchSpec) -> Sequence[BumpConfig]:
        """Return the bump configurations to generate.

        Empty if the architecture family does not have the fixed ``bump_pitch``.
        """
        if self.num is not None:
            return [BumpConfig(FIXED_NUM_BUMP_PITCH, self.num, f"_num_{self.num}")]
        return [
            BumpConfig(pitch, int(num))
            for pitch, num in arch_spec.bump_pitch_to_num.items()
            if self.bump_pitch in (None, pitch)
        ]

    def gather_scatter_sizes(self, fan_in_values: Sequence[str]) -> Sequence[Tuple[str, str]]:
        """Return the ``(gather, scatter)`` sizes to generate."""
        if self.gather_size is None and self.scatter_size is None:
            return [(size, size) for size in fan_in_values]
        gathers = fan_in_values if self.gather_size is None else [str(self.gather_size)]
        scatters = fan_in_values if self.scatter_size is None else [str(self.scatter_size)]
        return [(gather, scatter) for gather in gathers for scatter in scatters]


def _int_at_least(minimum: int) -> Any:
    def parse(text: str) -> int:
        value = int(text)
        if value < minimum:
            raise argparse.ArgumentTypeError(f"must be at least {minimum} (got {value})")
        return value

    parse.__name__ = "int"  # Shown by argparse for non-integer input.
    return parse


def add_sweep_arguments(parser: argparse.ArgumentParser, bump_pitches: Sequence[str]) -> None:
    """Add the options that fix individual sweep parameters to ``parser``.

    ``bump_pitches`` lists the pitches accepted by ``--bump-pitch``.
    """
    group = parser.add_argument_group(
        "sweep parameters", "Specified parameters are fixed; unspecified ones are swept."
    )
    group.add_argument(
        "--length-type", choices=VALID_LENGTH_TYPES, help="Fixed- or variable-length wires."
    )
    group.add_argument(
        "--directionality", choices=VALID_DIRECTIONALITIES, help="Interposer link directionality."
    )
    group.add_argument(
        "--dies",
        choices=tuple(DIE_CONFIG_TAGS),
        help="Die configuration.",
    )
    num_group = group.add_mutually_exclusive_group()
    num_group.add_argument(
        "--num",
        type=_int_at_least(1),
        help="Raw interdie_wire num (scatter-gather links per direction per tile). Uses "
        f"{FIXED_NUM_BUMP_PITCH} bump pitch delays.",
    )
    num_group.add_argument(
        "--bump-pitch",
        choices=tuple(bump_pitches),
        help="Bump pitch, which sets both num and the driver delays. Swept if neither this nor "
        "--num is given.",
    )
    group.add_argument(
        "-L",
        "--length",
        type=_int_at_least(2),
        help="Wire length in tiles (maximum length for varlen, which must be even).",
    )
    group.add_argument(
        "--scatter-size", type=_int_at_least(1), help="Scatter fan-out. Does not affect delays."
    )
    group.add_argument(
        "--gather-size",
        type=_int_at_least(1),
        help="Gather fan-in, which sets the driver delay. If neither this nor --scatter-size is "
        "given, both are swept together with equal sizes.",
    )


def parse_sweep_args(parser: argparse.ArgumentParser) -> Tuple[argparse.Namespace, SweepOptions]:
    """Parse the command line of a ``parser`` set up with ``add_sweep_arguments``.

    Exits with a usage error if the sweep parameters are inconsistent.
    """
    args = parser.parse_args()
    sweep = SweepOptions(**{field: getattr(args, field) for field in SweepOptions._fields})
    if sweep.length_type == "varlen" and sweep.length is not None and sweep.length % 2 != 0:
        parser.error(f"--length must be even for varlen (got {sweep.length})")
    return args, sweep


# ---------------------------------------------------------------------------
# Loading and template preparation
# ---------------------------------------------------------------------------


def load_template_tree(template_path: str) -> Any:
    """Parse an architecture XML template while preserving comments."""
    if not os.path.exists(template_path):
        raise FileNotFoundError(f"Template '{template_path}' not found.")
    return etree.parse(template_path, etree.XMLParser(remove_comments=False))


def _load_inputs(
    json_file: Union[str, os.PathLike, Mapping[str, Any]], template: Any
) -> Tuple[Mapping[str, Any], Any]:
    base_tree = (
        load_template_tree(os.fspath(template))
        if isinstance(template, (str, os.PathLike))
        else template
    )
    if isinstance(json_file, Mapping):
        return json_file, base_tree
    json_path = os.fspath(json_file)
    if not os.path.exists(json_path):
        raise FileNotFoundError(f"JSON file '{json_path}' not found.")
    with open(json_path, mode="r", encoding="utf-8") as f:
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
    """Compute ``(start, end, incr, num)`` ranges along an intersecting cut.

    The crossing cut at ``mid = dim / 2 - 1`` passes through the switch blocks at
    ``mid``, so no wires are placed there. The other tiles are covered by:
      - ``[0, mid - band_len]`` and ``[mid + band_len, dim - 1]``: ``num`` at every tile.
      - The overlap band in between: alternating tiles get the two halves of ``num``.
        The half whose tiles would include ``mid`` is split into one range on each side.
    """
    half_hi, half_lo = (num + 1) // 2, num // 2
    num_first, num_second = (half_hi, half_lo) if sign > 0 else (half_lo, half_hi)
    band_edge = band_len - 1

    # (start, end, incr, num), with start/end relative to mid.
    band_ranges = []
    for start, range_num in ((-band_edge, num_first), (1 - band_edge, num_second)):
        if start % 2 == 0:
            band_ranges += [(start, -2, "2", range_num), (2, band_edge, "2", range_num)]
        else:
            band_ranges.append((start, band_edge, "2", range_num))

    def loc(offset: int) -> str:
        return _offset_expr(f"{dim} / 2", offset - 1)

    return [
        ("0", loc(-band_len), None, num),
        *((loc(r[0]), loc(r[1]), r[2], r[3]) for r in band_ranges if r[0] <= r[1] and r[3] > 0),
        (loc(band_len), f"{dim} - 1", None, num),
    ]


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
    root: Any, lengths: Sequence[int], num: int, segmented_cuts: bool, centered: bool
) -> None:
    """Populate ``<interdie_wire>`` tags under every ``<auto_layout>/<interposer_cut>``."""
    cuts = root.xpath(".//layout/auto_layout/interposer_cut")
    if not cuts:
        raise ValueError("No <interposer_cut> tags found under <auto_layout>.")
    for cut in cuts:
        _populate_cut(cut, lengths, num, segmented_cuts, centered)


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
    root: Any, links: Sequence[Tuple[str, int, str]], sizes: Tuple[str, str], directionality: str
) -> None:
    """Update interposer ``sg_pattern`` tags with ``links`` = ``(suffix, length, seg_type)``
    and ``sizes`` = ``(gather, scatter)``.
    """
    matched = False
    for sg_name, (prefix, offset_attr, sign) in SG_PATTERN_DIRECTIONS.items():
        patterns = root.xpath(f".//scatter_gather_list/sg_pattern[@name='{sg_name}']")
        if not patterns:
            continue
        matched = True
        patterns[0].set("type", directionality)
        _first(patterns[0], "./gather/wireconn").set("num_conns", sizes[0])
        _first(patterns[0], "./scatter/wireconn").set("num_conns", sizes[1])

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
    gather_scatter_sizes: Sequence[Tuple[str, str]],
    directionality: str,
    path_prefix: str,
) -> None:
    """Emit one XML per ``(gather, scatter)`` size from a pre-configured ``group_tree``."""
    for gather, scatter in gather_scatter_sizes:
        xml_tree = copy.deepcopy(group_tree)
        _configure_scatter_gather(xml_tree.getroot(), links, (gather, scatter), directionality)
        etree.indent(_first(xml_tree.getroot(), ".//scatter_gather_list"), space="  ", level=1)
        fanout_tag = f"_fanout_{scatter}" if scatter != gather else ""
        out_path = f"{path_prefix}_fanin_{gather}{fanout_tag}.xml"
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
    params: Tuple[str, Sequence[float], BumpConfig, str, Sequence[str], Sequence[Tuple[str, str]]],
) -> None:
    """Build shared switch/segment/cut state for one fixed-length variant and write fan-ins."""
    wire_name, delays, bump, directionality, fan_ins, sizes = params
    length = _parse_length(wire_name)
    mux_name = f"{wire_name}_int_driver_{bump.pitch}_bump_{directionality}"
    tag = f"_{die_config.name_tag}" if die_config.name_tag else ""

    group_tree = copy.deepcopy(base_tree)
    _configure_switches(group_tree.getroot(), [(mux_name, delays)], directionality, fan_ins)
    _configure_segments(group_tree.getroot(), [("int_wire", length, mux_name)])
    _configure_cuts(
        group_tree.getroot(),
        [length],
        bump.num,
        die_config.segmented_cuts,
        False,
    )

    prefix = os.path.join(
        output_dir,
        f"{arch_spec.arch_prefix}_{wire_name}_int_{bump.pitch}_bump_{directionality}{tag}"
        f"{bump.name_tag}",
    )
    _write_fanin_variants(group_tree, [("", length, "int_wire")], sizes, directionality, prefix)


def generate_fixed_interposer_archs(
    json_file: Union[str, os.PathLike, Mapping[str, Any]],
    die_config: DieConfig,
    arch_spec: InterposerArchSpec,
    output_dir: str,
    sweep: SweepOptions = SweepOptions(),
) -> None:
    """Generate fixed-length 2.5D interposer architecture XML variants."""
    data, base_tree = _load_inputs(json_file, die_config.template)
    aliases = arch_spec.delay_pitch_aliases or {}
    os.makedirs(output_dir, exist_ok=True)

    for wire_name, wire_data in data["arches"].items():
        if sweep.length is not None and _parse_length(wire_name) != sweep.length:
            continue
        for bump in sweep.bump_configs(arch_spec):
            delay_pitch = aliases.get(bump.pitch, bump.pitch)
            for directionality in sweep.directionalities():
                _emit_fixed_variant(
                    base_tree,
                    die_config,
                    arch_spec,
                    output_dir,
                    (
                        wire_name,
                        wire_data[delay_pitch][directionality],
                        bump,
                        directionality,
                        data["fan_in_values"],
                        sweep.gather_scatter_sizes(data["fan_in_values"]),
                    ),
                )


def _emit_varlen_variant(
    base_tree: Any,
    die_config: DieConfig,
    arch_spec: InterposerArchSpec,
    output_dir: str,
    params: Tuple[
        str, Mapping[str, Any], BumpConfig, str, Sequence[str], Sequence[Tuple[str, str]]
    ],
) -> None:
    """Build shared switch/segment/cut state for one variable-length group and write fan-ins."""
    max_length, layers, bump, directionality, fan_ins, sizes = params
    delay_pitch = (arch_spec.delay_pitch_aliases or {}).get(bump.pitch, bump.pitch)
    length_delays = [(_parse_length(k), d[delay_pitch][directionality]) for k, d in layers.items()]
    lengths = [length for length, _ in length_delays]
    if any(length % 2 != 0 for length in lengths):
        raise ValueError(f"Variable-length wires must be even (got {lengths}).")

    group_tree = copy.deepcopy(base_tree)
    _configure_cuts(
        group_tree.getroot(),
        lengths,
        bump.num,
        die_config.segmented_cuts,
        True,
    )
    _configure_switches(
        group_tree.getroot(),
        [(f"L{l}_int_driver_{bump.pitch}_bump", d) for l, d in length_delays],
        directionality,
        fan_ins,
    )
    _configure_segments(
        group_tree.getroot(),
        [(f"int_wire_L{l}", l, f"L{l}_int_driver_{bump.pitch}_bump") for l in lengths],
    )

    tag = f"_{die_config.name_tag}" if die_config.name_tag else ""
    _write_fanin_variants(
        group_tree,
        [(f"_L{l}", l, f"int_wire_L{l}") for l in lengths],
        sizes,
        directionality,
        os.path.join(
            output_dir,
            f"{arch_spec.arch_prefix}_{max_length}_{directionality}_{bump.pitch}{tag}"
            f"{bump.name_tag}",
        ),
    )


def generate_varlen_interposer_archs(
    json_file: Union[str, os.PathLike, Mapping[str, Any]],
    die_config: DieConfig,
    arch_spec: InterposerArchSpec,
    output_dir: str,
    sweep: SweepOptions = SweepOptions(),
) -> None:
    """Generate variable-length 2.5D interposer architecture XML variants."""
    data, base_tree = _load_inputs(json_file, die_config.template)
    os.makedirs(output_dir, exist_ok=True)

    for max_length, layers in data["arches"].items():
        if sweep.length is not None and _parse_length(max_length) != sweep.length:
            continue
        for directionality in sweep.directionalities():
            for bump in sweep.bump_configs(arch_spec):
                _emit_varlen_variant(
                    base_tree,
                    die_config,
                    arch_spec,
                    output_dir,
                    (
                        max_length,
                        layers,
                        bump,
                        directionality,
                        data["fan_in_values"],
                        sweep.gather_scatter_sizes(data["fan_in_values"]),
                    ),
                )

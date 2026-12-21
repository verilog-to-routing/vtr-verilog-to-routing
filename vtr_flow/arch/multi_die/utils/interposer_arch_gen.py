"""Common generator for 2.5D interposer FPGA architecture variants.

Shared by the Hecate and Titan (Stratix IV / Stratix 10) interposer scripts to
emit fixed-length and variable-length variants across 2-die, 1x4, and 2x2 die
configurations on ``auto_layout``.
"""

import argparse
import copy
import os
import re
from typing import Any, Iterator, List, Mapping, NamedTuple, Optional, Sequence, Tuple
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

# Cut axis ("y" = horizontal cut, "x" = vertical cut) -> scatter-gather patterns crossing it.
CUT_AXIS_PATTERNS = {
    "y": ("interposer_sg_upward", "interposer_sg_downward"),
    "x": ("interposer_sg_rightward", "interposer_sg_leftward"),
}

DIE_TOPOLOGY_CUTS = {
    "": (("y", "H / 2 - 1"),),
    "1x4": (("y", "H / 4 - 1"), ("y", "H / 2 - 1"), ("y", "(3 * H) / 4 - 1")),
    "2x2": (("y", "H / 2 - 1"), ("x", "W / 2 - 1")),
}


class DieConfig(NamedTuple):
    """Parsed template XML and filename tag for one die configuration.

    Attributes:
        template: Parsed lxml tree for the base architecture XML.
        name_tag: Die-grid tag for filenames/dirs (``""``, ``"1x4"``, ``"2x2"``).
    """

    template: Any
    name_tag: str = ""

    @property
    def suffix(self) -> str:
        """Return ``"_{name_tag}"`` when ``name_tag`` is non-empty, else ``""``."""
        return f"_{self.name_tag}" if self.name_tag else ""


class InterposerArchSpec(NamedTuple):
    """Architecture-family filename prefix and bump-pitch wire counts.

    Attributes:
        arch_prefix: Filename prefix (e.g. ``"hecate_25d"``, ``"stratixiv_25d"``).
        bump_pitch_to_num: Bump pitch -> ``interdie_wire/@num`` per tile.
        delay_pitch_aliases: Optional bump-pitch -> JSON delay-key alias map
            (e.g. ``{"25um": "10um"}``).
    """

    arch_prefix: str
    bump_pitch_to_num: Mapping[str, int]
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
            BumpConfig(pitch, num)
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
    for axis_attr, loc_expr in DIE_TOPOLOGY_CUTS[die_topology]:
        etree.SubElement(auto_layout, "interposer_cut", {axis_attr: loc_expr})
        for sg_name in CUT_AXIS_PATTERNS[axis_attr]:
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


class _CutRange(NamedTuple):
    """One ``along_start``/``along_end``/``along_incr`` segment along an intersecting cut."""

    start: str
    end: str
    incr: Optional[str]
    num: int


class _WireSpec(NamedTuple):
    """Link name and offset range for one ``<interdie_wire>`` direction/length."""

    sg_link: str
    offset_start: int
    offset_end: int


def _compute_segmented_ranges(dim: str, band_len: int, num: int, sign: int) -> List[_CutRange]:
    """Compute ``along`` ranges along an intersecting cut.

    The crossing cut at ``mid = dim / 2 - 1`` passes through the switch blocks at
    ``mid``, so no wires are placed there. The other tiles are covered by:
      - ``[0, mid - band_len]`` and ``[mid + band_len, dim - 1]``: ``num`` at every tile.
      - The overlap band in between: alternating tiles get the two halves of ``num``,
        keeping total scatter-gather endpoints per tile at ``2 * num`` instead of ``4 * num``.
        The half whose tiles would include ``mid`` is split into one range on each side.
    """
    half_hi, half_lo = (num + 1) // 2, num // 2
    num_first, num_second = (half_hi, half_lo) if sign > 0 else (half_lo, half_hi)
    band_edge = band_len - 1

    band_ranges = []
    for start, range_num in ((-band_edge, num_first), (1 - band_edge, num_second)):
        if start % 2 == 0:
            band_ranges += [(start, -2, range_num), (2, band_edge, range_num)]
        else:
            band_ranges.append((start, band_edge, range_num))

    def loc(offset: int) -> str:
        delta = offset - 1
        return f"{dim} / 2" if delta == 0 else f"{dim} / 2 {'+' if delta > 0 else '-'} {abs(delta)}"

    return [
        _CutRange("0", loc(-band_len), None, num),
        *(
            _CutRange(loc(start), loc(end), "2", range_num)
            for start, end, range_num in band_ranges
            if start <= end and range_num > 0
        ),
        _CutRange(loc(band_len), f"{dim} - 1", None, num),
    ]


def _wire_spec(sg_name: str, length: int, centered: bool) -> _WireSpec:
    """Return the link name and offset bounds for one wire direction/length."""
    prefix, _, sign = SG_PATTERN_DIRECTIONS[sg_name]
    if centered:
        off = -sign * (length // 2)
        return _WireSpec(f"sg_{prefix}_L{length}", off, off)
    off_start, off_end = (-(length - 1), -1) if sign > 0 else (1, length - 1)
    return _WireSpec(f"sg_{prefix}", off_start, off_end)


def _emit_wire_tag(
    cut: Any, sg_name: str, spec: _WireSpec, wire_num: int, cut_range: Optional[_CutRange] = None
) -> None:
    attrs = {
        "sg_name": sg_name,
        "sg_link": spec.sg_link,
        "offset_start": str(spec.offset_start),
        "offset_end": str(spec.offset_end),
        "offset_increment": "1",
        "num": str(wire_num),
    }
    if cut_range is not None:
        attrs["along_start"] = cut_range.start
        attrs["along_end"] = cut_range.end
        if cut_range.incr is not None:
            attrs["along_incr"] = cut_range.incr
    etree.SubElement(cut, "interdie_wire", attrs)


def _populate_cut(
    cut: Any, lengths: Sequence[int], num: int, segmented_cuts: bool, centered: bool
) -> None:
    """Replace ``<interdie_wire>`` children of one ``<interposer_cut>``."""
    for wire in cut.findall("interdie_wire"):
        cut.remove(wire)

    is_horz = cut.get("y") is not None
    sg_names = CUT_AXIS_PATTERNS["y" if is_horz else "x"]

    if segmented_cuts:
        band_len = (max(lengths) // 2 + 1) if centered else lengths[0]
        for sg_name in sg_names:
            sign = SG_PATTERN_DIRECTIONS[sg_name][2]
            ranges = _compute_segmented_ranges("W" if is_horz else "H", band_len, num, sign)
            for length in lengths:
                spec = _wire_spec(sg_name, length, centered)
                for cut_range in ranges:
                    _emit_wire_tag(cut, sg_name, spec, cut_range.num, cut_range)
    else:
        for length in lengths:
            for sg_name in sg_names:
                _emit_wire_tag(cut, sg_name, _wire_spec(sg_name, length, centered), num)
    etree.indent(cut, space="  ", level=2)


def _configure_cuts(root: Any, lengths: Sequence[int], num: int, centered: bool) -> None:
    """Populate ``<interdie_wire>`` tags under every ``<auto_layout>/<interposer_cut>``.

    When both horizontal (``y``) and vertical (``x``) cuts are present (2x2),
    wires are segmented along each cut's overlap band so intersecting cuts do
    not double scatter-gather endpoint density.
    """
    cuts = root.xpath(".//layout/auto_layout/interposer_cut")
    if not cuts:
        raise ValueError("No <interposer_cut> tags found under <auto_layout>.")
    segmented_cuts = any(c.get("y") is not None for c in cuts) and any(
        c.get("x") is not None for c in cuts
    )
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
    root: Any, links: Sequence[Tuple[str, int, str]], directionality: str
) -> List[Tuple[Any, Any]]:
    """Populate interposer ``<sg_pattern>`` links and return ``(gather_wc, scatter_wc)`` pairs."""
    wireconns = []
    for sg_name, (prefix, offset_attr, sign) in SG_PATTERN_DIRECTIONS.items():
        patterns = root.xpath(f".//scatter_gather_list/sg_pattern[@name='{sg_name}']")
        if not patterns:
            continue
        pattern = patterns[0]
        pattern.set("type", directionality)
        wireconns.append(
            (_first(pattern, "./gather/wireconn"), _first(pattern, "./scatter/wireconn"))
        )

        sg_link_list = _first(pattern, "./sg_link_list")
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
    if not wireconns:
        raise ValueError("No interposer <sg_pattern> tags found in template XML.")
    etree.indent(_first(root, ".//scatter_gather_list"), space="  ", level=1)
    return wireconns


def _write_fanin_variants(
    group_tree: Any,
    wireconns: Sequence[Tuple[Any, Any]],
    gather_scatter_sizes: Sequence[Tuple[str, str]],
    path_prefix: str,
) -> None:
    """Emit one XML per ``(gather, scatter)`` size by updating ``num_conns`` in place."""
    for gather, scatter in gather_scatter_sizes:
        for gather_wc, scatter_wc in wireconns:
            gather_wc.set("num_conns", gather)
            scatter_wc.set("num_conns", scatter)
        fanout_tag = f"_fanout_{scatter}" if scatter != gather else ""
        out_path = f"{path_prefix}_fanin_{gather}{fanout_tag}.xml"
        group_tree.write(out_path, encoding="UTF-8", xml_declaration=True, pretty_print=True)
        print(f"Generated: {out_path}")


# ---------------------------------------------------------------------------
# Public generation entry points
# ---------------------------------------------------------------------------


class _ArchGroup(NamedTuple):
    """XML configuration shared across all fan-in variants of one architecture group."""

    lengths: Sequence[int]
    num: int
    centered: bool
    switch_delays: Sequence[Tuple[str, Sequence[float]]]
    seg_specs: Sequence[Tuple[str, int, str]]
    links: Sequence[Tuple[str, int, str]]
    path_prefix: str


def _emit_arch_group(
    base_tree: Any,
    group: _ArchGroup,
    directionality: str,
    fan_ins: Sequence[str],
    sizes: Sequence[Tuple[str, str]],
) -> None:
    """Configure switches, segments, cuts, and links once, then write all fan-in XMLs."""
    group_tree = copy.deepcopy(base_tree)
    root = group_tree.getroot()
    _configure_switches(root, group.switch_delays, directionality, fan_ins)
    _configure_segments(root, group.seg_specs)
    _configure_cuts(root, group.lengths, group.num, group.centered)
    wireconns = _configure_scatter_gather(root, group.links, directionality)
    _write_fanin_variants(group_tree, wireconns, sizes, group.path_prefix)


def _iter_sweep_arches(
    delay_data: Mapping[str, Any],
    arch_spec: InterposerArchSpec,
    sweep: SweepOptions,
) -> Iterator[Tuple[str, Any, BumpConfig, str, str]]:
    """Yield ``(arch_key, arch_entry, bump, delay_pitch, directionality)`` for selected variants."""
    aliases = arch_spec.delay_pitch_aliases or {}
    bumps = sweep.bump_configs(arch_spec)
    directionalities = sweep.directionalities()
    for arch_key, arch_entry in delay_data["arches"].items():
        if sweep.length is not None and _parse_length(arch_key) != sweep.length:
            continue
        for bump in bumps:
            delay_pitch = aliases.get(bump.pitch, bump.pitch)
            for directionality in directionalities:
                yield arch_key, arch_entry, bump, delay_pitch, directionality


def generate_fixed_interposer_archs(
    delay_data: Mapping[str, Any],
    die_config: DieConfig,
    arch_spec: InterposerArchSpec,
    output_dir: str,
    sweep: SweepOptions = SweepOptions(),
) -> None:
    """Generate fixed-length 2.5D interposer architecture XML variants."""
    sizes = sweep.gather_scatter_sizes(delay_data["fan_in_values"])
    os.makedirs(output_dir, exist_ok=True)

    for wire_name, wire_data, bump, delay_pitch, directionality in _iter_sweep_arches(
        delay_data, arch_spec, sweep
    ):
        length = _parse_length(wire_name)
        mux_name = f"{wire_name}_int_driver_{bump.pitch}_bump_{directionality}"
        _emit_arch_group(
            die_config.template,
            _ArchGroup(
                lengths=[length],
                num=bump.num,
                centered=False,
                switch_delays=[(mux_name, wire_data[delay_pitch][directionality])],
                seg_specs=[("int_wire", length, mux_name)],
                links=[("", length, "int_wire")],
                path_prefix=os.path.join(
                    output_dir,
                    f"{arch_spec.arch_prefix}_{wire_name}_int_{bump.pitch}_bump"
                    f"_{directionality}{die_config.suffix}{bump.name_tag}",
                ),
            ),
            directionality,
            delay_data["fan_in_values"],
            sizes,
        )


def generate_varlen_interposer_archs(
    delay_data: Mapping[str, Any],
    die_config: DieConfig,
    arch_spec: InterposerArchSpec,
    output_dir: str,
    sweep: SweepOptions = SweepOptions(),
) -> None:
    """Generate variable-length 2.5D interposer architecture XML variants."""
    sizes = sweep.gather_scatter_sizes(delay_data["fan_in_values"])
    os.makedirs(output_dir, exist_ok=True)

    for max_length, layers, bump, delay_pitch, directionality in _iter_sweep_arches(
        delay_data, arch_spec, sweep
    ):
        length_delays = [
            (_parse_length(k), d[delay_pitch][directionality]) for k, d in layers.items()
        ]
        lengths = [length for length, _ in length_delays]
        if any(length % 2 != 0 for length in lengths):
            raise ValueError(f"Variable-length wires must be even (got {lengths}).")
        _emit_arch_group(
            die_config.template,
            _ArchGroup(
                lengths=lengths,
                num=bump.num,
                centered=True,
                switch_delays=[(f"L{l}_int_driver_{bump.pitch}_bump", d) for l, d in length_delays],
                seg_specs=[
                    (f"int_wire_L{l}", l, f"L{l}_int_driver_{bump.pitch}_bump") for l in lengths
                ],
                links=[(f"_L{l}", l, f"int_wire_L{l}") for l in lengths],
                path_prefix=os.path.join(
                    output_dir,
                    f"{arch_spec.arch_prefix}_{max_length}_{directionality}_{bump.pitch}"
                    f"{die_config.suffix}{bump.name_tag}",
                ),
            ),
            directionality,
            delay_data["fan_in_values"],
            sizes,
        )

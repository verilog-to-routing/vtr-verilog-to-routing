# Hecate 2.5D and 3D FPGA Architecture Family

This directory contains architectures exploring 2.5D and 3D FPGA integration within the Verilog-to-Routing (VTR) flow.
The Hecate architectures are introduced in [3].
Some architectures are already in the folders, but due to the large number of total architectures we auto-generate the
architectures using the base architectures and connectivity/delay parameters stored in JSON/CSV files.

## How to generate the Hecate architectures

### 2.5D interposer architectures

Run the following command to generate the 2.5D Hecate architectures:

```bash
cd interposer
python generate_hecate_interposer_archs.py
```

#### Fixing sweep parameters

Each sweep parameter can be fixed on the command line. Parameters that are not specified are swept:

```bash
# Sweep only the wire length and num for 2-die, variable-length, unidirectional architectures
python generate_hecate_interposer_archs.py --length-type varlen --directionality unidir --dies 2x1 --scatter-size 32 --gather-size 64
```

| Option | Values | Default sweep |
|---|---|---|
| `--length-type` | `fixedlen`, `varlen` | both |
| `--directionality` | `unidir`, `bidir` | both |
| `--dies` | `2x1`, `4x1`, `2x2` | all (`4x1` outputs are tagged `1x4`) |
| `--num` | raw `interdie_wire` `num` (links per direction per tile) | not swept directly, set by the bump pitch |
| `--bump-pitch` | `10um`, `5um` | all |
| `-L`, `--length` | wire length in tiles (`Max_L` for `varlen`) | `L2`-`L34`, `Max_L12`-`Max_L34` |
| `--scatter-size`, `--gather-size` | scatter fan-out, gather fan-in | `4`, `8`, `16`, `32`, `64` |

* **Scatter/gather:** If neither size is given, they are swept together with equal sizes. If one is given, the other is swept independently. Driver delays depend only on the gather size.
* **`--num` and `--bump-pitch`:** Mutually exclusive. `--bump-pitch` sets both `num` and the driver delays. `--num` sets the raw `num` and uses the `10um` delays, so `10um` appears in the output names.
* **`--length`:** Must be one of the lengths in the delay tables (even, `2`-`34` for `fixedlen` and `12`-`34` for `varlen`). A length available for only one length type generates only that type.
* **Output names:** `_num_[NUM]` is added before `_fanin_` when `--num` is given, and `_fanout_[SCATTER]` is added at the end when the scatter and gather sizes differ.

### 3D switch-block architectures

Run the following command to generate the 3D switch-block architecture variants:

```bash
cd 3d
python generate_hecate_3d_sb_archs.py
```

### Interposer Connectivity Data and Generation Script

`interposer/generate_hecate_interposer_archs.py` generates both fixed-length and variable-length 2.5D interposer variants across three die configurations from the base templates:
* `interposer/hecate_25d_L18_int_10um_bump_unidir_fanin_32.xml` (2 dies, 1 cut -> `interposer_autogen_hecate_25D/`, `interposer_autogen_hecate_varlen_25D/`)
* `interposer/hecate_25d_L18_int_10um_bump_unidir_1x4_fanin_32.xml` (1x4 dies, 3 cuts -> `interposer_autogen_hecate_25D_1x4/`, `interposer_autogen_hecate_varlen_25D_1x4/`)
* `interposer/hecate_25d_L18_int_10um_bump_unidir_2x2_fanin_32.xml` (2x2 dies, 2 cuts -> `interposer_autogen_hecate_25D_2x2/`, `interposer_autogen_hecate_varlen_25D_2x2/`)

* **Fixed-length variants** read per-length driver delay tables from `interposer/int_fixedlen_connectivity.json` (`L2` through `L34`, step 2) and sweep bump pitches (`10um` -> `num=3`, `5um` -> `num=12`), directionalities (`unidir`, `bidir`), and gather/scatter fan-in/fan-out sizes (`4`, `8`, `16`, `32`, `64`).
* **Variable-length variants** read per-`Max_L*` delay tables from `interposer/int_varlen_connectivity.json` (`Max_L12` through `Max_L34`, step 2) and sweep the same bump pitches, directionalities, and fan-in/fan-out sizes, combining multiple centered wire lengths (`L2` through `Max_L*`) across each cut with per-length drivers, segments, and scatter-gather links. An example pre-generated variable-length architecture is included at `interposer/hecate_25d_Max_L28_unidir_10um_fanin_64.xml`.

## 1. FPGA Fabric

The base FPGA fabric is designed around a modern, high-performance process node:
* **Process Node:** Based on a 7nm fabric defined in [1], [2].
* **Logic & Memory:** Features Agilex-like Complex Logic Blocks (CLBs), Digital Signal Processing (DSP) blocks, and Block RAM (BRAM).
* **Intra-die Routing:** Utilizes a Stratix-IV-like intra-die routing architecture.

## 2. 2.5D Architectures

The 2.5D architectures explore various interposer configurations:
* **Bonding Technology:** 10µm microbump (µbump) and 5µm hybrid-bonding pitch.
* **Inter-die Routing:** Routing-based inter-die routing architecture, similar to Xilinx 7-Series.
* **Architecture Variations:** The architectures differ in:
  * **Interposer Segment Length (Fixed vs. Variable Length):** Fixed-length architectures use a single segment length across the cut, whereas variable-length architectures combine multiple wire lengths centered on the cut to balance short-distance delay and long-distance reach (see below).
  * **Interposer Wire Driver:** Variations in fan-in and fan-out.
  * **Bump Pitch:** Lower pitch results in more interposer wires per CLB (`10um` -> `num=3`, `5um` -> `num=12`).
* **Fixed-Length vs. Variable-Length Interposer Connectivity:**
  * **Fixed-Length (`L[WIRE_LENGTH]`):** Every interposer wire crossing a cut has the same length `L`. Using `<interdie_wire>` tags, wires are staggered at every integer offset from `-(L - 1)` to `-1` (upward/rightward) and `+1` to `+(L - 1)` (downward/leftward) from the cut, with `num` wires instantiated per offset. Each cut therefore spans `L - 1` tiles on each side and instantiates `(L - 1) * num` wires per tile along the cut in each direction, giving every tile in that band `2 * num` scatter-gather endpoints (`num` outgoing gathers and `num` incoming scatters).
  * **Variable-Length (`Max_L[MAX_WIRE_LENGTH]`):** Instead of a uniform wire length, each cut combines all even interposer wire lengths from `L2` up to `Max_L` in steps of 2 (`L2, L4, ..., Max_L`, with `Max_L` ranging from `12` to `34`). Each length `L` has its own segment (`int_wire_L<L>`), scatter-gather link (`sg_<DIR>_L<L>`), and SPICE-modeled driver (`L<L>_int_driver_<PITCH>_bump`), and is instantiated symmetrically across the cut via a dedicated `<interdie_wire>` tag at a single offset:
    * Upward/rightward wires (`sg_UP_L<L>`, `sg_RIGHT_L<L>`) start at `offset_start = offset_end = -L/2` and travel `+L` tiles to end at `+L/2` on the opposite die.
    * Downward/leftward wires (`sg_DOWN_L<L>`, `sg_LEFT_L<L>`) start at `offset_start = offset_end = +L/2` and travel `-L` tiles to end at `-L/2` on the opposite die.
    * As a result, a tile at distance `d` tiles from the cut (`1 <= d <= Max_L / 2`) connects across the cut using wires of length `L = 2d` (`L2` at distance `1`, `L4` at distance `2`, ..., `Max_L` at distance `Max_L / 2`). Signals near the cut benefit from shorter, lower-delay interposer wires, while tiles farther from the cut use longer wires to reach deeper into the neighboring die.
    * Each cut spans `Max_L / 2` tiles on each side and instantiates `(Max_L / 2) * num` wires per tile along the cut in each direction (`num` per length), maintaining the same `2 * num` scatter-gather endpoints per tile as the fixed-length architectures (in `2x2` configurations, `<interdie_wire>` tags are segmented along the crossing cut's `±Max_L / 2` overlap band so overlapping regions also maintain at most `2 * num` endpoints per tile.
    * See `interposer/hecate_25d_Max_L28_unidir_10um_fanin_64.xml` for a complete 2-die example (`L2` through `L28` at offsets `±1` through `±14`, `num=3` for 10µm pitch).
* **Architecture Naming Scheme:**
  - Fixed-length: `hecate_25d_L[WIRE_LENGTH]_int_[BUMP_PITCH]um_bump_[unidir|bidir][_1x4|_2x2]_fanin_[FANIN].xml`
  - Variable-length: `hecate_25d_Max_L[MAX_WIRE_LENGTH]_[unidir|bidir]_[BUMP_PITCH]um[_1x4|_2x2]_fanin_[FANIN].xml`
  - `[WIRE_LENGTH]`: length of fixed interposer segments in tiles (`2`–`34`, step 2)
  - `[MAX_WIRE_LENGTH]`: maximum interposer segment length in tiles for variable-length architectures (`12`–`34`, step 2; includes all even lengths from `L2` up to `Max_L`)
  - `[BUMP_PITCH]`: pitch of microbumps in um (`10` or `5`)
  - `[unidir|bidir]`: directionality of interposer links
  - `[_1x4|_2x2]`: optional die configuration tag (omitted for 2-die)
  - `[FANIN]`: fan-in of interposer wire drivers (`4`, `8`, `16`, `32`, or `64`)
* **Delay Models:** Delay values have been extracted using SPICE simulations (ASAP-7 7nm node for the active die and 45nm for the interposer based on the ITRS 2005 interconnect report).

## 3. 3D Architectures

The 3D architectures use the same FPGA fabric described in Section 1 with switch-block inter-layer connectivity.
Variants explore different pitches and fanin/fanouts:

* **Inter-die Connectivity:** 3D switch-blocks.
* **Architecture Variations:** The architectures differ in:
  * **Pitch:** Lower pitch allows more inter-layer connections per block.
  * **Directionality:** Bidirectional/unidirectional inter-layer links.
  * **Fan-in/Fan-out:** The number of wires driving/being driven by each inter-layer connection.
* **Architecture Naming Scheme:**
  - `hecate_3d_sb_[variant_id]_fanin_[FANIN]_fanout_[FANOUT]_[ESD]_7nm.xml`


### 3D CSV and Generation Script

The 3D switch-block architecture variants are generated from `3d/hecate_3d_sb_connectivity.csv` and the base architecture
`3d/hecate_3d_sb_10um_bidir_fanin_16_fanout_16_with_esd_7nm.xml`. This file can also be used directly as the default Hecate 3D
architecture without running the generator. Each CSV row describes one variant, and each variant is generated once with
`with_esd` and once with `without_esd` inter-die switches:

* `variant_id`: output architecture identifier.
* `pitch_um`: bump pitch in µm (5, 10, or 25).
* `connectivity`: inter-die link directionality (`bidir` or `unidir`).
* `fanin`: The number of wires that drive each inter-layer connection.
* `fanout`: The number of wires that are driven by each inter-layer connection.
* `clb_num`, `dsp_num`, `mem_num`: inter-layer connection counts per block type and per
  direction (`L_UP` and `L_DOWN`). Each value times two must be an integer.

`3d/generate_hecate_3d_sb_archs.py` reads each CSV row, reloads the template XML, and replaces the
`scatter_gather_list` section with the variant-specific mux names, directionality, and connection
counts. Generated files are written to `3d/hecate_3D/`.

## 4. 2D Architecture

A 2D FPGA fabric (same as 2.5D but without interposer cuts) is available in the 2d folder for reference and comparison
with 2.5D and 3D architectures.

---

## References
* **[1]** A. Arora et al., "Koios 2.0: Open-Source Deep Learning Benchmarks for FPGA Architecture and CAD Research," TCAD 2023
* **[2]** A. Boutros, F. Mahmoudi, A. Mohaghegh, S. More and V. Betz, "Into the Third Dimension: Architecture Exploration Tools for 3D Reconfigurable Acceleration Devices," FPT 2023
* **[3]** A. Poolad, S. Gholami Shahrouz, A. Boutros and V. Betz, "[Modeling, Optimizing and Exploring Multi-Die FPGA Routing Architectures](https://ieeexplore.ieee.org/document/11754250)," FPL 2026

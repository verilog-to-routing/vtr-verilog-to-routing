# Titan 2.5D Interposer FPGA Architecture Family

This directory extends the Titan Stratix IV (40nm) and Stratix 10 (14nm) FPGA captures into 2.5D multi-die architectures using routing-based interposer connectivity modeled similarly to Hecate 2.5D (see `../hecate/README.md`). The interposer delays and inter-die routing architecture types are based on [4].

Two standalone 2-die fixed-length architectures are included directly in this folder and serve as templates for generating the full architecture sweep:
* `stratixiv_25d_L20_int_40um_bump_unidir_fanin_64.xml` (Stratix IV, 2 dies, `L20`, `40um` pitch, `unidir`, fan-in/fan-out 64)
* `stratix10_25d_L14_int_16um_bump_unidir_fanin_64.xml` (Stratix 10, 2 dies, `L14`, `16um` pitch, `unidir`, fan-in/fan-out 64)

## How to Generate the Titan Interposer Architectures

Activate the Python virtual environment and run `generate_titan_interposer_archs.py` (safe to run from any working directory):

```bash
source .venv/bin/activate
python3 vtr_flow/arch/multi_die/titan_interposer/generate_titan_interposer_archs.py
```

Because the base Titan XML files are large (~3–5 MB each), generating the full sweep writes 3,480 XML files (~12.9 GiB of disk space). The script prints an estimated file count and disk size and asks for confirmation before generating. Pass `-y` / `--yes` to skip the prompt in non-interactive or CI runs:

```bash
python3 vtr_flow/arch/multi_die/titan_interposer/generate_titan_interposer_archs.py --yes
```

### Fixing Sweep Parameters

Each sweep parameter can be fixed on the command line. Parameters that are not specified are swept:

```bash
# Sweep only the wire length and num for 2-die, variable-length, unidirectional architectures
python3 generate_titan_interposer_archs.py --length-type varlen --directionality unidir --dies 2x1 --scatter-size 32 --gather-size 64
```

| Option | Values | Default sweep |
|---|---|---|
| `--length-type` | `fixedlen`, `varlen` | both |
| `--directionality` | `unidir`, `bidir` | both |
| `--dies` | `2x1`, `4x1`, `2x2` | all (`4x1` outputs are tagged `1x4`) |
| `--num` | raw `interdie_wire` `num` (links per direction per tile) | not swept directly, set by the bump pitch |
| `--bump-pitch` | `40um`, `25um` (Stratix IV), `16um`, `10um` (Stratix 10) | all |
| `-L`, `--length` | wire length in tiles (`Max_L` for `varlen`) | `L2`-`L34`, `Max_L12`-`Max_L34` |
| `--scatter-size`, `--gather-size` | scatter fan-out, gather fan-in | `4`, `8`, `16`, `32`, `64` |

* **Scatter/gather:** If neither size is given, they are swept together with equal sizes. If one is given, the other is swept independently. Driver delays depend only on the gather size.
* **`--num` and `--bump-pitch`:** Mutually exclusive. `--bump-pitch` sets both `num` and the driver delays. A Titan bump pitch only generates the family that has it. `--num` sets the raw `num` and uses the `10um` delays, so `10um` appears in the output names.
* **`--length`:** Any length of at least 2 is accepted, since delays come from curves. `varlen` requires an even length, so an odd length only generates `fixedlen` architectures.
* **Output names:** `_num_[NUM]` is added before `_fanin_` when `--num` is given, and `_fanout_[SCATTER]` is added at the end when the scatter and gather sizes differ.

### Generated Output Directories

`generate_titan_interposer_archs.py` uses the shared generator library in `../utils/interposer_arch_gen.py` and the physical-length quadratic delay curves in `int_delay_curves.json` to emit variants across three die configurations on `auto_layout`:

* **Stratix IV** (`stratixiv_25d_L20_int_40um_bump_unidir_fanin_64.xml`):
  * 2 dies, 1 cut (`y = H / 2 - 1`) -> `interposer_autogen_stratixiv_25D/`, `interposer_autogen_stratixiv_varlen_25D/`
  * 1x4 dies, 3 cuts (`y = H / 4 - 1`, `H / 2 - 1`, `(3 * H) / 4 - 1`) -> `interposer_autogen_stratixiv_25D_1x4/`, `interposer_autogen_stratixiv_varlen_25D_1x4/`
  * 2x2 dies, 2 intersecting cuts (`y = H / 2 - 1`, `x = W / 2 - 1`, segmented) -> `interposer_autogen_stratixiv_25D_2x2/`, `interposer_autogen_stratixiv_varlen_25D_2x2/`
* **Stratix 10** (`stratix10_25d_L14_int_16um_bump_unidir_fanin_64.xml`):
  * 2 dies, 1 cut -> `interposer_autogen_stratix10_25D/`, `interposer_autogen_stratix10_varlen_25D/`
  * 1x4 dies, 3 cuts -> `interposer_autogen_stratix10_25D_1x4/`, `interposer_autogen_stratix10_varlen_25D_1x4/`
  * 2x2 dies, 2 intersecting cuts (segmented) -> `interposer_autogen_stratix10_25D_2x2/`, `interposer_autogen_stratix10_varlen_25D_2x2/`

All `interposer_autogen_*` directories are ignored by `.gitignore`.

## 1. Base Fabrics and Bump-Pitch Scaling

Microbump counts per LAB are estimated from $\text{LAB area} / \text{pitch}^2$ and split evenly between outgoing (gather) and incoming (scatter) inter-die wires (`interdie_wire/@num` specifies the count per direction per tile):

### Stratix IV (40nm)
* **Base Fabric:** Titan Stratix IV architecture capture (`vtr_flow/arch/titan/stratixiv_arch.timing.xml`).
* **LAB Area:** Estimated at ~8,100 um² by scaling the 60nm Stratix III LAB area (22,100 um², reported in [1]) down to 40nm.
* **Bump Pitches:**
  * `40um` (1,600 um²/bump): $8{,}100 / 1{,}600 = 5.06 \rightarrow$ 4 symmetric bumps/LAB (`num=2` per direction: 2 outgoing + 2 incoming).
  * `25um` (625 um²/bump): $8{,}100 / 625 = 12.96 \rightarrow$ 12 symmetric bumps/LAB (`num=6` per direction: 6 outgoing + 6 incoming).
* **Intra-Die Scatter-Gather Connectivity:** Gathers from all switchpoints (`0, 1, 2, 3`) of intra-die `L4` wires on all four sides (`rltb`) and scatters to switchpoint `0` of `L4` wires on all four sides (`rltb`).

### Stratix 10 (14nm)
* **Base Fabric:** Titan 2.0 Intel Stratix 10 architecture capture (`vtr_flow/arch/titan/stratix10_arch.timing.xml`, [2]).
* **LAB Area:** Estimated at ~1,600 um² based on COFFE modeling in [3].
* **Bump Pitches:**
  * `16um` (256 um²/bump): $1{,}600 / 256 = 6.25 \rightarrow$ 6 symmetric bumps/LAB (`num=3` per direction: 3 outgoing + 3 incoming).
  * `10um` (100 um²/bump): $1{,}600 / 100 = 16.0 \rightarrow$ 16 bumps/LAB (`num=8` per direction: 8 outgoing + 8 incoming).
* **Intra-Die Scatter-Gather Connectivity:**  All length 4 wires (H and V) that cross the switch box where a gather point is can contribute input switches and are gathered. At the scatter point, the interposer wire drives the start (switchpoint '0') of the selected number of wires, all of which are drawn from the set of H4 and V4 wires that start on any of the four sides of the switch block.

## 2. Interposer Connectivity and Naming Scheme

* **Layout Scope:** Interposer cuts are defined on `auto_layout`, the only layout in these architectures (the fixed device layouts of the base Titan captures are not included).
* **Fixed-Length (`L[WIRE_LENGTH]`):** Sweeps even wire lengths `L2` through `L34` (step 2). Upward/rightward wires start at offsets `-(L - 1)` to `-1` and downward/leftward wires at `+1` to `+(L - 1)`, giving $2(L - 1)\cdot\text{num}$ total interposer wires per tile crossing a cut (e.g., at $W = 300$, ~25% channel-width ratio occurs near `L20` for S4 `40um`, `L8` for S4 `25um`, `L14` for S10 `16um`, and `L6` for S10 `10um`).
* **Variable-Length (`Max_L[MAX_WIRE_LENGTH]`):** Sweeps `Max_L12` through `Max_L34` (step 2), combining all even lengths `L2` through `Max_L` symmetrically centered on each cut at offsets `±L/2`, giving $\text{Max\_L}\cdot\text{num}$ total interposer wires per tile crossing a cut.
* **2x2 Segmented Cuts:** Where orthogonal cuts intersect in `2x2` configurations, each `<interdie_wire>` tag is split into `along_start`/`along_end`/`along_incr` ranges so tiles inside the crossing cut's overlap band receive half of `num` from each cut (alternating between rounded-up and rounded-down halves when `num` is odd), keeping total scatter-gather endpoints per tile capped at `2 * num`. No interposer wires are placed at the row or column of switch blocks that the crossing cut passes through (`x = W / 2 - 1` for the horizontal cut, `y = H / 2 - 1` for the vertical cut).
* **Architecture Naming Scheme:**
  * Fixed-length: `[stratixiv|stratix10]_25d_L[WIRE_LENGTH]_int_[BUMP_PITCH]um_bump_[unidir|bidir][_1x4|_2x2]_fanin_[FANIN].xml`
  * Variable-length: `[stratixiv|stratix10]_25d_Max_L[MAX_WIRE_LENGTH]_[unidir|bidir]_[BUMP_PITCH]um[_1x4|_2x2]_fanin_[FANIN].xml`
  * `[FANIN]`: gather/scatter fan-in/fan-out (`4`, `8`, `16`, `32`, or `64`).

## 3. Interposer Delay Model

Interposer driver delays are computed from curves $D(x) = ax^2 + bx + c$ (in ps, $x$ in $\mu\text{m}$) stored in `int_delay_curves.json`. The quadratic term is fixed to the distributed-RC (Elmore) wire delay $0.38\,r c\,x^2$ with $r = 0.8675934142\,\Omega/\mu\text{m}$ and $c = 0.0002\,\text{pF}/\mu\text{m}$, giving $a = 6.59371 \times 10^{-5}\,\text{ps}/\mu\text{m}^2$ for every curve. The linear terms $b$ and $c$ are least-squares fitted to the residual delay $D - ax^2$, separately per bump pitch (`10um`, `5um`), directionality (`unidir`, `bidir`), and fan-in (`64`, `32`, `16`, `8`, `4`), against the Hecate 2.5D `Max_L34` variable-length SPICE delay tables (`../hecate/interposer/int_varlen_connectivity.json`, lengths `L2`–`L34`, which use a single fixed driver size across lengths, unlike the fixed-length tables; originally simulated for a 45nm passive interposer with a 7nm active die using $x = 150 + 24.57641145 \cdot L_{\text{tiles}}\,\mu\text{m}$).

For each Titan fabric, the physical interposer wire length $x$ (in $\mu\text{m}$) is evaluated as $x = 150 + L_{\text{tile}} \cdot L_{\text{tiles}}$:
* **Stratix IV:** $L_{\text{tile}} = 90\,\mu\text{m}$ ($\sqrt{8{,}100\,\mu\text{m}^2}$)
* **Stratix 10:** $L_{\text{tile}} = 40\,\mu\text{m}$ ($\sqrt{1{,}600\,\mu\text{m}^2}$)

> **Caveat:** Bump pitches larger than `10um` (`40um` and `25um` for Stratix IV; `16um` for Stratix 10) reuse the `10um` delay curves and do not model the larger bump parasitic capacitance or active-die technology differences (40nm / 14nm vs. 7nm), and longer Stratix IV wire lengths extrapolate beyond the Hecate fitting range ($199\text{--}986\,\mu\text{m}$).

---

## References
* **[1]** "Quantifying the Gap Between FPGA and Custom CMOS to Aid Microarchitectural Design" by Henry Wong, Vaughn Betz, and Jonathan Rose
* **[2]** "Titan 2.0: Enabling Open-Source CAD Evaluation with a Modern Architecture Capture" by Kimia Talaei Khoozani, Arash Ahmadian Dehkordi, and Vaughn Betz
* **[3]** "Math Doesn't Have to be Hard: Logic Block Architectures to Enhance Low-Precision Multiply-Accumulate on FPGAs" by Andrew Boutros, Mohamed Eldafrawy, Sadegh Yazdanshenas, and Vaughn Betz
* **[4]** "[Modeling, Optimizing and Exploring Multi-Die FPGA Routing Architectures](https://ieeexplore.ieee.org/document/11754250)" by Amirhossein Poolad, Soheil Gholami Shahrouz, Andrew Boutros, and Vaughn Betz

# VTR Codebase Layout

## Top-Level Components

| Directory | Purpose |
|-----------|---------|
| `vpr/` | Core FPGA CAD tool: pack, place, route, timing |
| `parmys/` | Yosys-based synthesis frontend (replaces Odin) |
| `mosaic/` | Yosys mosaic frontend (`-start mosaic`; see `mosaic/README.md`) |
| `odin_ii/` | Legacy synthesis frontend (disabled by default) |
| `abc/` | Logic optimization (external, do not modify directly) |
| `ace2/` | Activity estimation for power analysis |
| `libs/` | Shared libraries used by VPR and other tools |
| `vtr_flow/` | Flow scripts, architectures, benchmarks, regression tasks |
| `utils/` | Standalone utilities (FASM, VQM, route diagnostics) |
| `doc/` | RST documentation (served at docs.verilogtorouting.org) |

## VPR Internal Structure (`vpr/src/`)

| Subdirectory | Responsibility |
|--------------|---------------|
| `base/` | Core data structures: atom netlist, clustered netlist, block locations. `vpr_context.h` defines all major contexts and `globals.h` exposes the global `g_vpr_ctx` accessor. |
| `analytical_place/` | Default analytical placement (AP) engine. Entry point: `analytical_placement_flow.h` / `run_analytical_placement_flow()`. Subdirectories: `common/` (`APNetlist`, `PartialPlacement`), `global_placement/` (Stage 1: analytical solver + iterative partial legalization), `full_legalization/` (Stage 2: flat-to-clustered legalization), `detailed_placement/` (Stage 3: post-legalization optimization) |
| `pack/` | Prepacking and clustering (LUT/FF packing into CLBs). Entry point: `pack.h` / `try_pack()` |
| `place/` | Simulated annealing placement. Entry point: `place.h` / `try_place()`. Subdirectories: `delay_model/` (placement delay models), `move_generators/` (SA move types), `timing/` (placement timing criticalities) |
| `route/` | Maze routing and connection router. Entry point: `route.h` / `route()`. Subdirectories: `router_lookahead/` (lookahead cost computation), `rr_graph_generation/` (building the routing resource graph) |
| `timing/` | Static timing analysis integration (uses Tatum library in `libs/EXTERNAL/libtatum`) |
| `analysis/` | Post-route analysis and reporting |
| `draw/` | Qt6/EZGL graphical visualization |
| `noc/` | Network-on-Chip placement support |
| `power/` | Power estimation |
| `util/` | Shared VPR utilities (`vpr_utils.h`) used across multiple stages |
| `server/` | VPR server mode for external tool integration |

## VPR Data Flow

Default flow (Analytical Placement, when no stage flags are given):

```
AtomNetlist → Prepacker → Analytical Placement → Router
```

AP integrates packing and placement, producing a `ClusteredNetlist` and `BlkLocRegistry` for routing. The traditional separate flow (`--pack --place --route`) runs:

```
AtomNetlist → Prepacker → Packer → ClusteredNetlist → Placer → Router
```

All major VPR data structures are held in contexts accessible via `g_vpr_ctx` (`vpr/src/base/globals.h`). `vpr_context.h` defines the full set of contexts and is the best starting point for seeing what data exists at each stage.

## Shared Libraries (`libs/`)

| Library | Purpose |
|---------|---------|
| `libarchfpga` | FPGA architecture XML parser (`read_xml_arch_file.h`) and data structures (`physical_types.h`) |
| `libvtrutil` | Common utilities: logging, data structures (`vtr_vector`, `vtr_ndmatrix`, etc.) |
| `librrgraph` | Routing resource graph (RRG) data structures and serialization |
| `libpugiutil` | XML parsing helpers wrapping pugixml |
| `libvtrcapnproto` | Cap'n Proto binary serialization for RR graphs and router lookahead |
| `liblog` | Logging infrastructure |
| `librtlnumber` | RTL number representation |

## External Code (`libs/EXTERNAL/`)

`libs/EXTERNAL/` holds third-party code. Do not modify it directly. Make changes in the upstream repository, then bring them into VTR:

- **Git submodules:** `eigen`, `libcatch2`, `libezgl`, `libsdcparse`, `sockpp`, `yaml-cpp`, `yosys` and `yosys-slang`.
- **Git subtrees**, synced with `dev/external_subtrees.py`: `libargparse`, `libblifparse`, `libtatum` and `capnproto`.
- **Copied in manually:** `libpugixml`.

The `abc/` directory at the repo root is also a subtree and should not be modified directly.

## VTR Flow (`vtr_flow/`)

| Subdirectory | Content |
|---|---|
| `scripts/` | Python flow orchestration (`run_vtr_flow.py`, `run_vtr_task.py`, `python_libs/vtr/parse_vtr_task.py`) |
| `tasks/regression_tests/` | Regression task configs and golden results |
| `arch/` | FPGA architecture XML files |
| `benchmarks/` | Benchmark circuits (Verilog, BLIF) including VTR, Koios, Titan |

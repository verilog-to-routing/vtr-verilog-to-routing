# VTR Agent Guide

Guidance for AI coding agents working in this repository.

## Detailed Guides

Read the relevant guide in `doc/agents/` before working in that area:

- `doc/agents/coding.md` — C++/Python style, formatting, Doxygen, assertions, errors, logging
- `doc/agents/codebase.md` — repo layout, VPR stages/data flow, `g_vpr_ctx`, external code
- `doc/agents/build.md` — `make` targets, build types, cache gotchas, faster dev builds
- `doc/agents/testing.md` — unit tests, VTR flow/task runs, regression tests, golden results

## Working Rules

- **No autonomous builds or test runs.** Only build or run tests when prompted. Suggest a build at natural checkpoints or when you need compiler output.
- **No autonomous commits or PRs.** VTR requires humans to author all commits and pull requests. Produce code and explanations for review; never add `Co-Authored-By` lines.
- **Do not edit external code directly.** `libs/EXTERNAL/` and `abc/` come from upstream repos (see `doc/agents/codebase.md`).
- **Stay architecture-agnostic.** VTR reads the target FPGA architecture from XML at runtime (`libarchfpga`); never hardcode architecture-specific assumptions in CAD algorithms.

## Project Overview

VTR (Verilog-to-Routing) is an open-source FPGA CAD framework (Verilog → place-and-route):

1. **Parmys** (`parmys/`) or **Mosaic** (`mosaic/`) — Yosys-based synthesis frontends (Yosys is external)
2. **ABC** (`abc/`) — Logic optimization and tech-mapping (external; skipped by Mosaic, which runs Yosys's internal ABC)
3. **VPR** (`vpr/`) — Packing, placement, routing, and timing analysis (**primary development target**)

## Essential Commands

Always invoke `make` from the repo root (never `cmake` directly); build output goes in `build/`.

```shell
# Build
make -j$(nproc) vpr            # build VPR only (or `make` for everything)

# Python environment (required for vtr_flow/scripts/ and run_reg_test.py)
source .venv/bin/activate      # run `make env` first if .venv does not exist

# Tests (when prompted)
make && make test              # build and run unit tests
./run_reg_test.py vtr_reg_basic       # fast smoke regression (~1 min)
./run_reg_test.py vtr_reg_strong -j4  # main functionality suite (~20 min)
```

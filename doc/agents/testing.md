# VTR Testing Guide

Use **unit tests** (Catch2) for isolated APIs and data structures, and **regression tests** for end-to-end CAD changes (since most VPR stages require full architectures/netlists). Activate the Python venv (`source .venv/bin/activate`) before running Python flow or regression scripts.

## Unit Tests

```shell
make && make test                                      # build and run all unit tests
make -j$(nproc) test_vpr                               # build one test binary
(cd build && ctest -R test_vpr --output-on-failure)    # run via CTest (sets cwd, skips reconfigure)

# Run Catch2 directly (test_vpr from vpr/test, test_fasm from utils/fasm/test for fixture paths)
(cd vpr/test && ../../build/vpr/test_vpr --list-tests)
(cd vpr/test && ../../build/vpr/test_vpr edge_groups_create_sets)
(cd vpr/test && ../../build/vpr/test_vpr "[vpr]")
```

Test directories and binaries:
- `vpr/test/` → `build/vpr/test_vpr` (auto-globbed, excluding `test/gui/`)
- `vpr/test/gui/` → `build/vpr/test/gui/test_vpr_gui` (when `VPR_USE_EZGL=on`; list files in `vpr/test/gui/CMakeLists.txt`; run with `make gui-tests` or `make gui-tests-unit`)
- `libs/libarchfpga/test/` → `build/libs/libarchfpga/test_archfpga` (auto-globbed)
- `libs/libvtrutil/test/` → `build/libs/libvtrutil/test_vtrutil` (auto-globbed)
- `utils/fasm/test/` → `build/utils/fasm/test_fasm` (list files in `utils/fasm/CMakeLists.txt`)

## Running VPR, the VTR Flow & Regression Suites

All commands below run from the repo root:

```shell
# Single circuit through VTR flow (note: circuit first, then arch; extra flags go to VPR)
./vtr_flow/scripts/run_vtr_flow.py <circuit.v> <arch.xml> [vpr_args...]

# VPR directly on a BLIF (note: arch first, then circuit)
./build/vpr/vpr <arch.xml> <circuit.blif> [vpr_args...]

# Full regression suites
./run_reg_test.py vtr_reg_basic -j4                    # smoke (~1 min)
./run_reg_test.py vtr_reg_strong -j4                   # main suite (~20 min)

# Single regression task (runs + parses automatically)
./vtr_flow/scripts/run_vtr_task.py regression_tests/vtr_reg_strong/strong_timing -j4
./vtr_flow/scripts/run_vtr_task.py regression_tests/vtr_reg_strong/strong_timing -check_golden

# Compare QoR across two runs (or `-t <task>` against golden)
./vtr_flow/scripts/qor_compare.py baseline/parse_results.txt new/parse_results.txt -o comparison.xlsx
```

## Adding a Regression Test

New features **must** add a fast (< 1 min) task in `vtr_reg_strong`:

```shell
mkdir -p vtr_flow/tasks/regression_tests/vtr_reg_strong/strong_mytest/config
cp vtr_flow/tasks/regression_tests/vtr_reg_strong/strong_timing/config/config.txt \
   vtr_flow/tasks/regression_tests/vtr_reg_strong/strong_mytest/config/
# Edit config.txt (arch, circuits, VPR flags), then run and generate golden:
./vtr_flow/scripts/run_vtr_task.py regression_tests/vtr_reg_strong/strong_mytest -j4
./vtr_flow/scripts/run_vtr_task.py regression_tests/vtr_reg_strong/strong_mytest -create_golden
./vtr_flow/scripts/run_vtr_task.py regression_tests/vtr_reg_strong/strong_mytest -check_golden
```

Register the new task by appending `regression_tests/vtr_reg_strong/strong_mytest` to `vtr_flow/tasks/regression_tests/vtr_reg_strong/task_list.txt`.

## Updating Golden Results

Only regenerate golden results when the developer asks for it. Rebuild VPR first, then:

```shell
./vtr_flow/scripts/run_vtr_task.py regression_tests/vtr_reg_strong/<task> -j4
./vtr_flow/scripts/run_vtr_task.py regression_tests/vtr_reg_strong/<task> -create_golden
./vtr_flow/scripts/run_vtr_task.py regression_tests/vtr_reg_strong/<task> -check_golden
```

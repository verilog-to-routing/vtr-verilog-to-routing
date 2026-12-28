# VTR Build Guide

Always build from the repo root with `make` — never invoke `cmake` directly. The Makefile wrapper prevents in-source builds and writes artifacts to `build/`. VTR requires C++20.

```shell
make -j$(nproc)                                      # full release build
make -j$(nproc) vpr                                  # VPR only
make BUILD_TYPE=debug -j$(nproc) vpr                 # debug build (-O0 -g3)
make BUILD_TYPE=release_strict -j$(nproc) vpr        # warnings as errors (matches CI)
make CMAKE_PARAMS="-DVTR_ASSERT_LEVEL=3" vpr         # enable VTR_ASSERT_SAFE (matches CI)
make CMAKE_PARAMS="-DVTR_ENABLE_SANITIZE=ON" vpr     # pass CMake options (see CMakeLists.txt)
make ensure-gui / make ensure-headless               # explicit GUI / headless full build
make env                                             # create .venv and install Python deps
```

**Cache gotcha:** `CMAKE_PARAMS` persist in `build/CMakeCache.txt` until changed or `make distclean`, whereas `BUILD_TYPE` does not. Every `make` call — including `make test` and `make format` — reconfigures as `release` unless `BUILD_TYPE` is passed again. Supported `BUILD_TYPE` values: `release` (default), `RelWithDebInfo`, `debug`, with optional `_strict` (warnings as errors) or `_pgo` suffix.

## Faster Dev Builds

- Build only the target you need (`make -j$(nproc) vpr` or `test_vpr`).
- Disable IPO on non-debug builds (`CMAKE_PARAMS="-DVTR_IPO_BUILD=off"` — IPO is already off for `debug`).
- Skip Yosys/synthesis plugins when only working on VPR (`CMAKE_PARAMS="-DWITH_PARMYS=OFF -DWITH_MOSAIC=OFF"`).
- `ccache` is used automatically when on `PATH` (override with `BUILD_USING_CCACHE=off`).

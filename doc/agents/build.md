# VTR Build Guide

Always build from the root directory using `make` — never invoke `cmake` directly, as the Makefile wrapper handles configuration correctly and prevents in-source builds.

```shell
# Standard build
make

# Debug build
make BUILD_TYPE=debug

# Build only a specific target, with parallel jobs
make -j8 vpr

# Build with specific CMake options
make CMAKE_PARAMS="-DVTR_ENABLE_SANITIZE=true"
```

Build artifacts go in `build/`, shared by all build types. Options passed in `CMAKE_PARAMS` stay in the CMake cache until changed or until `make distclean`. `BUILD_TYPE` does not. Every `make` call, including `make test` and `make format`, reconfigures as `release` unless `BUILD_TYPE=debug` is passed again.

## Dependencies

Eigen and Cap'n Proto are bundled, so no system package is needed for either.

- **Eigen** is a git submodule and is required. Configure fails with a fatal error if it is missing, so run `git submodule update --init`.
- **Cap'n Proto** is built from the in-tree copy. It is controlled by the CMake option `VTR_ENABLE_CAPNPROTO`, default ON. With OFF, binary RR graph, lookahead and delay model I/O is compiled out and fails at runtime if used.

VPR looks for these system libraries at configure time:

- **Qt6:** when `VPR_USE_EZGL` is `auto`, graphics are enabled only if Qt6 is found.
- **TBB and OpenMP:** dropped quietly when missing.
- **ZLIB:** always linked, so it is required.
- **ortools:** only with `VPR_ENABLE_NOC_SAT_ROUTING`.

## Key CMake Options

Pass via `CMAKE_PARAMS="-DOPTION=value"`:

- `VTR_ASSERT_LEVEL` — 0–4, controls assertion density (default 2)
- `VTR_ENABLE_SANITIZE` — address/leak/UB sanitizers
- `VTR_ENABLE_PROFILING` — gprof profiling
- `VPR_USE_EZGL` — graphics library (auto/on/off)
- `WITH_PARMYS` — build Parmys Yosys plugin (default ON)
- `WITH_MOSAIC` — build mosaic Yosys plugin (default ON)
- `WITH_ODIN` — build legacy Odin frontend (default OFF)
- `VTR_IPO_BUILD` — interprocedural optimization (default auto/on); set to `off` during development to reduce build times and improve debuggability

Yosys is built when `WITH_PARMYS` or `WITH_MOSAIC` is on. At least one of those two options must be on.

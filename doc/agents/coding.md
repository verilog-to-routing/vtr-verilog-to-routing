# VTR Coding Conventions

Please follow these conventions in new code and in any line you change in existing code, even when the surrounding code uses a different style. Leave code you are not otherwise changing as it is.

## Formatting

```shell
# Format C/C++ (requires clang-format)
make format

# Format Python (requires black)
make format-py

# Python lint check
./dev/pylint_check.py                   # Check non-grandfathered files
./dev/pylint_check.py path/to/file.py   # Check specific file
```

C/C++ formatting applies to: `vpr/`, `libs/libarchfpga`, `libs/libvtrutil`, `libs/libpugiutil`, `libs/liblog`, `libs/librrgraph` (except `src/io/gen/`), `libs/librtlnumber`, `odin_ii/`.

## Naming

| Element | Convention | Example |
|---|---|---|
| Classes | `PascalCase` | `DecompNetlistRouter` |
| Functions and variables | `snake_case` | `estimate_wirelength()`, `net_count` |
| Private and protected data members and methods | trailing `_` | `count_`, `update_state_()` |
| Enums | `enum class` with `e_` prefix | `e_heap_type` |
| Enum values | `UPPER_CASE` | `BINARY_HEAP` |
| Data structs (no member functions other than constructors) | `t_` prefix | `t_dijkstra_data` |
| Source and header files | `snake_case` | `router_lookahead_map.cpp` |

- Prefer `enum class` over a plain `enum` for new enums.
- Choose descriptive names. Abbreviations are fine when they are widely understood, such as `id` or `ctx`.

## Files

- `#pragma once` goes on the first line of every header, before any comment.
- Every new source and header file starts with a `@file` doc comment whose `@brief` says what the file contains. In a header, it goes right after `#pragma once`.

```cpp
#pragma once

/**
 * @file
 * @brief Tracks how many pins of each cluster are in use.
 */
```

## Doc Comments

All non-trivial functions, classes, structs and data members need a Doxygen comment.

- Use `///` for a short doc comment of a few lines. For a longer one, either `///` or `/** */` is fine.
- Document data members with a trailing `///<` when the lines stay within 120 characters. Use a `///` comment on the line above for a member whose comment does not fit or needs an index range line.
- Try to keep a run of related members in one style, without switching between `///<` and `///` from one member to the next.
- A function's doc comment belongs at its declaration in the header, or at the `static` declaration at the top of the `.cpp`. There is no need to repeat it at the definition.
- For a multi-dimensional container, put the index ranges on their own line after the description, as `/// [0..num_x-1][0..num_y-1]`.
- Comments in headers should say what an API does and, if it is not obvious, why. Comments in `.cpp` files should explain how the code works, where the code is not self-explanatory.

```cpp
/// @brief Tracks how many pins of each cluster are in use.
class PinUsageTracker {
  public:
    /// @brief Returns the number of used pins in the given cluster.
    int num_used_pins(ClusterBlockId blk_id) const { return num_used_pins_[blk_id]; }

  private:
    int max_pins_;                                   ///< Pin limit of the largest tile type
    vtr::vector<ClusterBlockId, int> num_used_pins_; ///< Number of used pins in each cluster

    /// Number of used pins for each cluster and pin class
    /// [0..num_clusters-1][0..num_classes-1]
    vtr::NdMatrix<int, 2> used_pins_per_class_;
};
```

## Comments

- Use `//` for implementation comments, with a space after `//`, and keep `/* */` out of them. Argument labels such as `foo(/*is_flat=*/true)` are fine.
- Keep comments short and easy to read. Two short sentences are usually clearer than one long one.
- Describe what the code does instead of relying on the name of a technique. For example, "accept a worse move with probability exp(-delta / T)" is clearer than "Metropolis criterion".
- A comment that explains a skip or special case is most useful directly above that statement.
- Separate the logical steps of a function with empty lines, and try to avoid long blocks of interleaved code and comments without any.
- There is no need to restate what the code plainly does.
- When you change code, remember to update the comments that describe it.

## Types and Functions

- Please write out type names. Keep `auto` for iterators, lambdas, structured bindings, or a type too long to read.
- Pass scalars, enums and strong IDs by value instead of by `const&`.
- Prefer defining one-line member functions in the class body rather than in the `.cpp`.
- Prefer range-based `for` loops where possible.
- If a function takes too many separate arguments, consider grouping the related ones into a struct. Reuse an existing struct where one fits. A new struct that only bundles a few arguments for one function is usually not worth it.
- Prefer simple code over clever code. Template metaprogramming, SFINAE, and interfaces that mix templates with virtual functions are best avoided unless they are needed.
- Before writing a new helper, check whether there is already one you can reuse or extend.

```cpp
RRNodeId sink_node = rr_graph.edge_sink_node(edge); // explicit type
auto it = net_to_block.find(net_id);                // iterator
```

## Assertions

Assertions are enabled by `VTR_ASSERT_LEVEL` (default 2), not by the build type. Please use these instead of a bare `assert()`:
- `VTR_ASSERT(cond)`: cheap checks of preconditions, postconditions and invariants. Feel free to add one wherever such a check is cheap. Enabled at level 2 and above, so it is on by default in every build type.
- `VTR_ASSERT_SAFE(cond)`: expensive checks. Enabled at level 3 and above, so it is off by default, even in debug builds. Most CI builds use level 3. To run these checks locally, build with `CMAKE_PARAMS="-DVTR_ASSERT_LEVEL=3"`.

Use `VTR_ASSERT_MSG` or `VTR_ASSERT_SAFE_MSG` with a message when the condition alone does not explain the failure.

## Fatal Errors

Use `VPR_FATAL_ERROR(type, ...)` for unrecoverable errors instead of `exit()`, `abort()`, a raw `throw` or `VTR_ASSERT(false)`. Pick the category that matches the failing stage, such as `VPR_ERROR_ROUTE`, `VPR_ERROR_PLACE` or `VPR_ERROR_ARCH`. If none of them fit, use `VPR_ERROR_OTHER`. Categories are defined in `libs/libvtrutil/src/vpr_error.h`.

In `libs/libarchfpga`, use `archfpga_throw(filename, line, fmt, ...)`.

Assertions are meant for invariants that correct code never violates. They are not the right tool for bad input or unexpected runtime state. `VTR_ASSERT(false)` should only mark code paths that are unreachable by design.

## Logging

Please use the VTR logging macros instead of `printf` or `std::cerr`:
- `VTR_LOG(...)`: informational
- `VTR_LOG_WARN(...)`: warnings
- `VTR_LOG_ERROR(...)`: errors

## Data Structures

VPR uses strongly typed IDs, such as `AtomNetId` and `ClusterBlockId`, as indices into collections. Index them with `vtr::vector<IdType, T>`, not `std::vector<T>`, so that indexing with the wrong ID type fails to compile.

For multi-dimensional arrays, use `vtr::NdMatrix<T, N>` instead of nested `std::vector`. It uses a single contiguous allocation.

## Global Context (`g_vpr_ctx`)

VPR's global state is reachable through `g_vpr_ctx` (declared in `vpr/src/base/globals.h`). Use the const accessors for reading, such as `g_vpr_ctx.placement()`, and the `mutable_*()` methods only when writing, such as `g_vpr_ctx.mutable_placement()`.

Where possible, pass data through function parameters instead of reaching into `g_vpr_ctx`, so that data flow stays explicit. Using `g_vpr_ctx` is reasonable when the alternative would thread many parameters through a deep call stack.

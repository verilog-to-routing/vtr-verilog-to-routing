# VTR Coding Conventions

Follow these rules in new code and in every line you change in existing code, even when the surrounding code uses a different style. Do not restyle code you are not otherwise changing.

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

- Use `enum class` for new enums, not a plain `enum`.
- Use descriptive names. Avoid abbreviations unless they are widely understood, such as `id` or `ctx`.

## Files

- Make `#pragma once` the first line of every header, before any comment.
- Start every new source and header file with a `@file` doc comment whose `@brief` says what the file contains. In a header, put it right after `#pragma once`.

```cpp
#pragma once

/**
 * @file
 * @brief Tracks how many pins of each cluster are in use.
 */
```

## Doc Comments

VTR requires Doxygen comments on all non-trivial functions, classes, structs and data members.

- Use `///` for a short doc comment of a few lines.
- Use `///` or `/** */` for a long doc comment.
- Document data members with a trailing `///<` when the lines stay within 120 characters. Use a `///` comment on the line above for a member whose comment does not fit or needs an index range line.
- Keep a run of related members in one style. Do not alternate between `///<` and `///` from one member to the next.
- Put a function's doc comment at its declaration in the header, or at the `static` declaration at the top of the `.cpp`. Do not repeat it at the definition.
- For a multi-dimensional container, put the index ranges on their own line after the description, as `/// [0..num_x-1][0..num_y-1]`.
- In headers, say what an API does and, if not obvious, why. In `.cpp` files, explain how, only where the code is not self-explanatory.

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

- Use `//` for implementation comments, with a space after `//`. Do not use `/* */` for implementation comments. Argument labels such as `foo(/*is_flat=*/true)` are fine.
- Write short, plain sentences. Do not join clauses with semicolons or em dashes unless necessary.
- Describe the behaviour instead of naming a technique. Write "accept a worse move with probability exp(-delta / T)", not "Metropolis criterion".
- Put a comment that explains a skip or special case directly above that statement.
- Use empty lines to separate the logical steps of a function. Avoid long blocks of interleaved code and comments with no empty lines.
- Do not restate what the code plainly does.
- Update comments when you change the code they describe.

## Types and Functions

- Write explicit type names. Use `auto` only for iterators, lambdas, structured bindings, or a type too long to read.
- Pass scalars, enums and strong IDs by value, not by `const&`.
- Prefer defining one-line member functions in the class body rather than in the `.cpp`.
- Prefer range-based `for` loops where possible.
- Group related parameters into a struct instead of passing too many separate arguments. Reuse an existing struct where one fits, and avoid adding a new struct just to bundle a few arguments for one function.
- Prefer simple code. Avoid template metaprogramming, SFINAE, and interfaces that mix templates with virtual functions unless they are needed.
- Search for an existing helper before writing a new one. Reuse or extend it.

```cpp
RRNodeId sink_node = rr_graph.edge_sink_node(edge); // explicit type
auto it = net_to_block.find(net_id);                // iterator
```

## Assertions

Assertions are enabled by `VTR_ASSERT_LEVEL` (default 2), not by the build type. Use these instead of a bare `assert()`:
- `VTR_ASSERT(cond)`: cheap checks of preconditions, postconditions and invariants. Add one wherever such a check is cheap. Enabled at level 2 and above, so it is on by default in every build type.
- `VTR_ASSERT_SAFE(cond)`: expensive checks. Enabled at level 3 and above, so it is off by default, even in debug builds. Most CI builds use level 3. To run these checks locally, build with `CMAKE_PARAMS="-DVTR_ASSERT_LEVEL=3"`.

Use `VTR_ASSERT_MSG` or `VTR_ASSERT_SAFE_MSG` with a message when the condition alone does not explain the failure.

## Fatal Errors

Use `VPR_FATAL_ERROR(type, ...)` for unrecoverable errors. Do not report errors with `exit()`, `abort()`, a raw `throw` or `VTR_ASSERT(false)`. Pick the category that matches the failing stage, such as `VPR_ERROR_ROUTE`, `VPR_ERROR_PLACE` or `VPR_ERROR_ARCH`. Use `VPR_ERROR_OTHER` when none fit. Categories are defined in `libs/libvtrutil/src/vpr_error.h`.

In `libs/libarchfpga`, use `archfpga_throw(filename, line, fmt, ...)`.

Assertions are for invariants that correct code never violates, not for bad input or unexpected runtime state. Use `VTR_ASSERT(false)` only to mark code paths that are unreachable by design.

## Logging

Use the VTR logging macros instead of `printf` or `std::cerr`:
- `VTR_LOG(...)`: informational
- `VTR_LOG_WARN(...)`: warnings
- `VTR_LOG_ERROR(...)`: errors

## Data Structures

VPR uses strongly typed IDs, such as `AtomNetId` and `ClusterBlockId`, as indices into collections. Index them with `vtr::vector<IdType, T>`, not `std::vector<T>`, so that indexing with the wrong ID type fails to compile.

For multi-dimensional arrays, use `vtr::NdMatrix<T, N>` instead of nested `std::vector`. It uses a single contiguous allocation.


## Global Context (`g_vpr_ctx`)

VPR's global state is reachable through `g_vpr_ctx` (declared in `vpr/src/base/globals.h`). Use the const accessors for reading, such as `g_vpr_ctx.placement()`, and the `mutable_*()` methods only when writing, such as `g_vpr_ctx.mutable_placement()`.

Prefer passing data through function parameters over reaching into `g_vpr_ctx`, so that data flow stays explicit. Use `g_vpr_ctx` when the alternative would thread many parameters through a deep call stack.

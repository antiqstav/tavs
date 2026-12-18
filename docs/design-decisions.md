# Tavs Design Decisions

Short architecture decision records documenting the core tradeoffs in Tavs v2.0.

## ADR-1: Stack-Based Bytecode VM
- **Choice:** Single-threaded stack-based bytecode VM with contiguous byte instructions.
- **Consequences:** Compact codegen and clean CFG stack-effect verification.

## ADR-2: Checked Signed 64-Bit Integer Arithmetic Before Host Operations
- **Choice:** Every overflow and divide-by-zero check runs in `checked_math.hpp` before host signed operations; `-9223372036854775808` is parsed via unsigned magnitude arithmetic.
- **Evidence:** Boundary tests in `tests/vm_tests.cpp` and 200-program differential testing against an independent AST oracle in `tests/diff_and_fuzz_tests.cpp`.

## ADR-3: Flat Pre-Allocated Call-Frame Locals Pool
- **Context:** Baseline v1.0 benchmarks (`benchmarks/report.md`) showed `fib_rec` dropping from ~`95 M ops/s` to `66.4 M ops/s` due to per-`CALL` heap allocations of `std::vector<std::optional<Value>>`.
- **Choice:** Replace per-frame local vectors with two flat pre-reserved VM vectors (`locals_values_` and `locals_init_`), storing only `(locals_base, local_count)` inside each `DebugFrameView`. Returning shrinks both vectors back to `locals_base`, releasing dead local GC roots immediately with zero heap allocations per call.
- **Evidence:** Measured before/after comparison recorded in `benchmarks/report.md`.

## ADR-4: Non-Moving Mark-and-Sweep GC with Explicit Root Protection
- **Context:** Strings and mutable arrays have dynamic lifetimes extending beyond a single expression or call frame.
- **Choice:** Individually allocated `HeapObject` nodes (`ObjString`, `ObjArray`) linked on `Heap`, collected via stop-the-world iterative worklist mark-and-sweep over VM operand stack, initialized active local slots, and `TempRootGuard`. `Chunk` stores immutable `Constant` values with zero GC pointers.
- **Consequences:** Reclaims unreachable object graphs including cycles; pointers remain stable without moving/updating handles. Verified under `gc_stress_mode` (collect on every allocation) and direct cycle tests in `tests/m8_extensions_tests.cpp`.

## ADR-5: Type-Compatible Local Slot Reuse
- **Context:** Monotonic slot allocation grew frame sizes across sequential sibling blocks.
- **Choice:** When a `{ ... }` block scope closes in `Checker`, its non-parameter slots return to a per-`Type` free pool for reuse by subsequent blocks. Because slot types remain fixed, `.tbc` metadata and CFG verification remain 100% sound.

## ADR-6: Safe Constant Folding and Peephole Bytecode Optimizer
- **Choice:** Fold only pure non-trapping constant expressions (preserving short-circuit behavior and leaving division-by-zero/overflow unfolded so runtime traps occur at the exact original point), eliminate redundant `JUMP next_pc`, and deduplicate constant pools. Exposed via `--no-opt` for baseline A/B comparison and verified against the unoptimized path and AST oracle in `tests/diff_and_fuzz_tests.cpp`.

## ADR-7: Source-Line Stepping Semantics in the Debugger
- **Context:** Multiple bytecode instructions frequently share a single source line.
- **Choice:** `step` (`s`) advances until `(function_index, source_line)` changes to a mapped location; line breakpoints fire only on entry to `(function_index, line)`, while `stepi` (`si`) and `baddr` operate at exact bytecode instruction granularity.

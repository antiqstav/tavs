# Tavs Design Decisions

Short architecture decision records documenting the core tradeoffs in Tavs v1.0–v3.0.

## ADR-1: Stack-Based Bytecode VM
- **Choice:** Single-threaded stack-based bytecode VM with contiguous byte instructions.
- **Consequences:** Compact codegen, deterministic CFG verification, and a clean foundation for native lowering.

## ADR-2: Checked Signed 64-Bit Integer Arithmetic Before Host Operations
- **Choice:** Every overflow and divide-by-zero check runs in `checked_math.hpp` before host signed operations; `-9223372036854775808` is parsed via unsigned magnitude arithmetic.
- **Evidence:** Boundary tests in `tests/vm_tests.cpp` and 200-program differential testing against an independent AST oracle in `tests/diff_and_fuzz_tests.cpp`.

## ADR-3: Flat Pre-Allocated Call-Frame Locals Pool
- **Context:** v1.0 benchmarks showed `fib_rec` bottlenecked on per-`CALL` heap allocations of `std::vector<std::optional<Value>>`.
- **Choice:** Two flat pre-reserved VM vectors (`locals_values_` and `locals_init_`) sliced per frame by `(locals_base, local_count)`. Returning shrinks back to `locals_base` with zero heap allocations per call.

## ADR-4: Non-Moving Mark-and-Sweep GC with Explicit Root Protection
- **Choice:** Individually allocated `HeapObject` nodes (`ObjString`, `ObjArray`) collected via iterative worklist mark-and-sweep over VM operand stack, active local slots, and `TempRootGuard`. `Chunk` constants hold no GC pointers.
- **Evidence:** Cycle reclamation and `--gc-stress` tests in `tests/m8_extensions_tests.cpp`.

## ADR-5: Separate Exact Fixed-Point `dec` (Scale 4, Half-to-Even) and IEEE-754 `f64`
- **Context:** Financial pricing/P&L/fees require deterministic decimal rounding without binary floating-point drift, while volatility and statistical modeling require IEEE-754 `f64`.
- **Choice:** Represent `dec` as signed 64-bit integer scaled by `10,000` (4 fractional digits), implement portable 128-bit intermediate `*` and `/` with explicit IEEE Round Half-to-Even (`src/vm/decimal_math.hpp`, no `__int128` compiler extension required), and forbid all implicit mixing between `int`, `dec`, and `f64`.
- **Evidence:** Verified bit-for-bit against both an independent C++ reference and Python's `decimal.Decimal(ROUND_HALF_EVEN)` over 100,000 positions (`tests/financial_tests.cpp`, `examples/host_python/portfolio_demo.py`).

## ADR-6: Zero-Copy Immutable Borrowed Views (`view<T>`) with Call-Epoch Lifetime Guards
- **Context:** Copying millions of prices/quantities into managed VM arrays defeats embedding performance and triggers GC pressure.
- **Choice:** Pass contiguous 8-byte aligned host buffers (`const int64_t*`, `const double*`) across the C ABI as non-escaping, read-only `view<int>`, `view<dec>`, `view<f64>` handles. Views cannot be mutated, returned, or stored in heap arrays, are never freed by GC, and are invalidated immediately when the host call returns.
- **Evidence:** Static/verifier/runtime escape tests (`tests/financial_tests.cpp`) and alignment/bounds safety tests (`tests/jit_and_ffi_tests.cpp`).

## ADR-7: Versioned Pure-C Embedding ABI (`tavs_c`)
- **Context:** Financial hosts are typically C++ engines or Python research/risk pipelines; exposing C++ STL types or exceptions across shared-library boundaries is ABI-fragile.
- **Choice:** Export a pure-C99 shared library (`include/tavs_c.h`, `tavs_c.dll` / `libtavs_c.so`) with opaque `tavs_runtime*` / `tavs_module*` handles, POD `tavs_value` unions, `try/catch` boundaries preventing any C++ exception from unwinding across C, and a thin Python `ctypes` wrapper (`bindings/python/tavs.py`) supporting zero-copy `array.array` buffers (and contiguous NumPy arrays when installed).

## ADR-8: Direct In-Memory x86-64 W^X Native JIT Backend
- **Context:** Interpreting tight loops over 100,000+ positions in a switch-based VM leaves 15x–90x performance on the table, while adding an LLVM dependency is heavy and not installed on every developer machine.
- **Choice:** Build a self-contained ~950-line x86-64 machine-code compiler (`src/native/jit_x64.cpp`) targeting verified numeric functions (`int`, `dec`, `f64`, `bool`, `view<T>`, JIT-to-JIT `CALL`) with W^X executable pages (`VirtualAlloc`/`VirtualProtect` on Windows, `mmap`/`mprotect` on Linux). Inline checked integer/decimal/SSE2/bounds-check code runs directly on the CPU while `DEC_MUL`/`DEC_DIV`/`DEC_ROUND` invoke `extern "C"` wrappers around `decimal_math.hpp` for bit-exact parity.
- **Consequences:** 0.10 ms JIT compile time, **17x–89x** speedup over the bytecode VM, and **46x–76x** speedup over Python stdlib references with 100% trap & value parity verified in `tests/jit_and_ffi_tests.cpp`. Tradeoff: scalar SSE2 without register allocation or SIMD vectorization leaves `f64` loops ~5.5x–8.3x behind MSVC `/O2` auto-vectorized C++, and non-x86-64 platforms cleanly fall back to the bytecode VM.

## ADR-9: Three-Layer `@noalloc` Enforcement & Honest Scope
- **Choice:** Enforce `@noalloc` transitively in the Checker, Verifier, and VM runtime (`noalloc_depth`) and report exact per-call `vm_heap_allocations`, `vm_heap_bytes_allocated`, `vm_peak_live_bytes`, and GC pauses via `tavs_profile`.
- **Limitation:** Guarantees zero **VM-managed heap allocations** and zero GC triggers during the call; host OS/Python allocations outside the Tavs runtime are explicitly out of scope.

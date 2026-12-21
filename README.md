# Tavs

**Tavs** is an original C++20 statically typed programming language, optimizing bytecode compiler, `.tbc` v3.0 binary verifier, managed-heap virtual machine with mark-and-sweep GC, **in-memory x86-64 W^X native JIT backend**, and **versioned C/Python embedding runtime** designed for deterministic financial computing (named after yours truly).

## Features (v3.0 — Financial Computing)

- **Financial Numeric Semantics:**
  - Exact fixed-point **`dec`** (signed 64-bit scaled by `10,000` / 4 fractional digits, portable 128-bit intermediate multiply & divide with explicit **IEEE Round Half-to-Even / Banker's Rounding**, checked overflow & division-by-zero).
  - IEEE-754 **`f64`** for statistics, volatility, and numerical modeling (`f64_sqrt`, IEEE `NaN` comparison semantics).
  - Checked 64-bit **`int`**, `bool`, `string`, mutable homogeneous arrays `T[]`, and `unit`.
  - **Zero implicit numeric mixing** — all conversions are explicit (`dec_from_int`, `dec_round`, `dec_abs`, `dec_to_f64`, `f64_to_dec`, `int_to_f64`, `f64_to_int`).
- **Zero-Copy Borrowed Host Views (`view<int>`, `view<dec>`, `view<f64>`):**
  - Immutable, bounds-checked, non-escaping views over contiguous 8-byte aligned C++ `std::vector` or Python `array.array` buffers (pointer + length, **0 bytes copied**, alignment-checked at the C ABI, call-epoch invalidated on return, never freed by GC).
- **Predictable Memory & `@noalloc`:**
  - `@noalloc` functions are enforced transitively in the **Type Checker**, **Bytecode Verifier**, and **VM Runtime**, guaranteeing **zero VM-managed heap allocations** and zero GC pauses during execution. (Clearly scoped to VM-managed heap allocations, not host OS/Python allocations.)
  - Per-call `tavs_profile` reports instructions executed, VM heap allocations/bytes, peak live bytes, GC collections/pauses, borrowed views bound, and native vs VM dispatch.
- **Native x86-64 W^X JIT Backend (`src/native/jit_x64.cpp`):**
  - Compiles verified numeric Tavs functions (including multi-function JIT-to-JIT `CALL`s and zero-copy `view<T>` loops) directly into `PAGE_EXECUTE_READ` / `PROT_READ|PROT_EXEC` x86-64 machine code in ~0.1 ms, preserving all overflow, div-by-zero, bounds, depth, and instruction-budget checks with bit-for-bit VM parity.
- **Versioned C ABI & Python Embedding (`include/tavs_c.h`, `bindings/python/tavs.py`):**
  - Pure C99 shared library (`tavs_c.dll` / `libtavs_c.so`) with opaque handles, zero C++ exceptions crossing the boundary, and a Python `ctypes` wrapper with zero-copy `array.array` views.
- **Versioned Modules & `.tbc` v3.0:**
  - `export` function visibility (preserved even with `--strip-debug`), `import "rel.tavs";` with cycle detection and diamond deduplication, and `.tbc` v3.0 files embedding `compiler_version`, `dec_scale = 10000`, `rounding_mode = HalfEven`, and imported `dependencies`.
- **Core Language, Optimizer, GC & Debugger (v1.0–v2.0):**
  - Safe constant folding + peephole optimizer, flat pre-allocated VM locals pool, non-moving mark-and-sweep GC, interactive source/bytecode debugger (`tavs debug`), and **11 CTest suites** (C++ unit, financial rounding, VM-vs-JIT parity & trap tests, C ABI safety, 200-program differential AST oracle, 1,500 bounded fuzz runs, and automated Python binding tests).

### Postponed / Not Implemented
- Apache Arrow C Data Interface, multi-threaded execution, SIMD auto-vectorization in the JIT, closures, and non-ASCII identifiers.

## Architecture

```text
  C++ / Python Host (zero-copy array.array / std::vector buffers)
         │
         ▼
  include/tavs_c.h + src/ffi/   Versioned C ABI (tavs_c.dll / libtavs_c.so) & bindings/python/tavs.py
         │
         ▼
  src/frontend/   Multi-file import loader ─▶ Lexer ─▶ Parser ─▶ Checker (@noalloc, dec/f64/view) ─▶ Compiler
         │
         ▼
  src/bytecode/   Module (.tbc v3.0 + metadata) ─▶ Optimizer ─▶ Serializer ─▶ Verifier (CFG + @noalloc)
         │                                                                          │
         ├──────────────────────────────────────────────────────────────────────────┤
         ▼                                                                          ▼
  src/vm/         Stack VM (GC Heap, call-epoch views, Profiler, Debugger)   src/native/  x86-64 W^X JIT
```

- `include/tavs_c.h` & `src/ffi/tavs_c.cpp` — Versioned C99 embedding ABI (`tavs_c` shared library).
- `bindings/python/tavs.py` — Python `ctypes` binding with zero-copy `BorrowedView`.
- `src/native/jit_x64.hpp/.cpp` — Direct x86-64 W^X native machine-code backend (Windows x64 + Linux x86-64).
- `src/vm/decimal_math.hpp` — Portable 128-bit scale-4 fixed-point decimal math (IEEE Round Half-to-Even).
- `examples/finance/` — [`portfolio.tavs`](examples/finance/portfolio.tavs) + [`math_helpers.tavs`](examples/finance/math_helpers.tavs).
- `examples/host_cpp/` & `examples/host_python/` — End-to-end C++ ([`portfolio_host.cpp`](examples/host_cpp/portfolio_host.cpp)) and Python ([`portfolio_demo.py`](examples/host_python/portfolio_demo.py)) financial embedding demos.
- `docs/` — [Language Specification](docs/language.md), [Bytecode & `.tbc` v3.0 Format](docs/bytecode.md), and [Design Decisions](docs/design-decisions.md).

## Build, Test & Run (Windows x64 — MSVC + Ninja + Python 3)

Verified on Windows x64 with Visual Studio 18 BuildTools (`cl` 19.51), CMake 4.3.1, Ninja 1.13.2, and Python 3.14.7. Open an **x64 Native Tools Command Prompt for VS** (or run `vcvars64.bat`), then:

```bat
cmake -S . -B build/debug -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/debug
ctest --test-dir build/debug --output-on-failure

cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/release
ctest --test-dir build/release --output-on-failure
```

### Run the Financial Demos & Benchmarks (Release)
```bat
build\release\tavs_host_cpp.exe
python examples\host_python\portfolio_demo.py build\release\tavs_c.dll
build\release\tavs_finance_bench.exe
build\release\tavs_bench.exe
```

### CLI Commands
```bat
build\release\tavs.exe check examples\finance\portfolio.tavs
build\release\tavs.exe compile examples\finance\portfolio.tavs -o build\release\portfolio.tbc --strip-debug
build\release\tavs.exe disassemble build\release\portfolio.tbc
build\release\tavs.exe run examples\strings_and_arrays.tavs
build\release\tavs.exe debug examples\factorial.tavs
```

## Example (`examples/finance/portfolio.tavs`)

```text
import "math_helpers.tavs";

export @noalloc fn portfolio_net_pnl(
    qty: view<int>,
    entry: view<dec>,
    mark: view<dec>,
    fee_rate: dec
) -> dec {
    let n = len(qty);
    let i = 0;
    let total = 0.0000d;
    while i < n {
        let q = dec_from_int(qty[i]);
        let gross = q * (mark[i] - entry[i]);
        let abs_notional = dec_abs(q * mark[i]);
        let fee = calc_fee(abs_notional, fee_rate);
        total = total + gross - fee;
        i = i + 1;
    }
    return total;
}
```

## Financial Benchmark Highlights (Release, Windows x64, `N = 100,000` positions)

Measured on Intel Core Ultra 7 155H, MSVC 19.51 `/O2`, Python 3.14.7 — full methodology, transfer-vs-compute breakdown, and core VM results in [benchmarks/report.md](benchmarks/report.md):

| Workload (`100,000` elements, `0` bytes copied, `0` VM heap allocs) | Python Reference | Tavs Bytecode VM | Tavs Native x86-64 JIT | C++ Reference | Native JIT Speedup |
|---|---:|---:|---:|---:|---|
| `portfolio_net_pnl` (`dec` scale 4, Half-to-Even) | `175.65 ms` (`Decimal`) | `63.80 ms` | **`3.75 ms`** | `2.48 ms` | **46.7x** vs Python / **17.0x** vs VM (`1.52x` of C++) |
| `portfolio_return_volatility` (`f64` two-pass stdev) | `41.38 ms` (`stdev`) | `43.36 ms` | **`0.49 ms`** | `0.09 ms` | **76.4x** vs Python / **87.7x** vs VM |
| `portfolio_vwap_f64` (`int` + `f64`) | — | `42.87 ms` | **`0.48 ms`** | `0.06 ms` | **89.1x** vs VM |

Native JIT compilation of all 4 functions (`5,658` bytes) took **`0.102 ms`**; binding 4 Python `array.array` views took **`15.1 us`** (`0` bytes copied). Every engine agreed bit-for-bit (`$-34,202.4500`) on `portfolio_net_pnl`.

## References & Credits
Designed and implemented from scratch in C++20 for Tavs, informed by architectural concepts from:
- *The Java Virtual Machine Specification, Chapter 2* (runtime frames, local variable arrays, operand stacks)
- *Crafting Interpreters* by Robert Nystrom (bytecode chunk layout, stack VM, and mark-and-sweep GC concepts)
- Official CMake documentation

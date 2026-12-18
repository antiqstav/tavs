# Tavs Benchmark Report (v3.0 Financial Computing & Core VM)

## Environment & Build Configuration

- **OS:** Microsoft Windows NT 10.0.26300.0 (AMD64)
- **CPU:** Intel(R) Core(TM) Ultra 7 155H (22 logical processors)
- **Compiler:** MSVC `19.51.36260` (x64, Visual Studio 18 BuildTools)
- **Python Runtime:** CPython `3.14.7` (standard library `ctypes`, `array`, `decimal`, `statistics`)
- **Build System:** CMake `4.3.1-msvc1` + Ninja `1.13.2`
- **Build Type:** `Release` (`-DCMAKE_BUILD_TYPE=Release`, C++20, `/W4 /permissive- /utf-8`)
- **Runners:**
  - `build\release\tavs_finance_bench.exe` ([finance_bench.cpp](finance_bench.cpp))
  - `python examples\host_python\portfolio_demo.py build\release\tavs_c.dll` ([portfolio_demo.py](../examples/host_python/portfolio_demo.py))
  - `build\release\tavs_bench.exe` ([bench_runner.cpp](bench_runner.cpp))

---

## 1. Financial Computing Workloads (`N = 100,000` positions, Release x64)

Module: [`examples/finance/portfolio.tavs`](../examples/finance/portfolio.tavs) importing [`examples/finance/math_helpers.tavs`](../examples/finance/math_helpers.tavs).

### Compilation, JIT, and Transfer Overhead (Measured Separately)

| Phase | Measured Time | Details |
|---|---:|---|
| Frontend compile + import + verify | `0.991 ms` | Multi-file `portfolio.tavs` + `math_helpers.tavs` |
| Native x86-64 W^X JIT compile | `0.102 ms` | 4 functions, `5,658` bytes of RX machine code |
| Zero-copy view bind (Python `array.array`) | `0.015 ms` (`15.1 us`) | Pointer + length only (`0` bytes copied) |
| Avoided C++ copy baseline (`3 x 800 KB`) | `0.077 ms` (`0.077 - 0.141 ms`) | Pure `std::vector` copy of `2.4 MB` avoided by `view<T>` |

### Execution Time: C++ Reference vs Tavs Bytecode VM vs Tavs Native x86-64 JIT

Every engine is verified outside the timed loop to produce the **exact** result (`$-34,202.4500` bit-for-bit for `portfolio_net_pnl`; `0.0102523219` within `1e-12` for `portfolio_return_volatility`; `50.515294` for `portfolio_vwap_f64`) with **`vm_heap_allocations = 0`** and **`gc_collections = 0`**:

| Workload (`N = 100,000`) | C++ Reference median (ms) | Tavs Bytecode VM median (ms) | Tavs Native x86-64 JIT median (ms) | JIT Min–Max (ms) | JIT vs VM | JIT / C++ | VM Heap Allocs |
|---|---:|---:|---:|---:|---:|---:|---:|
| `portfolio_net_pnl` (`dec` scale 4, Half-to-Even, cross-fn `calc_fee`) | `2.476` | `63.802` | **`3.751`** | `3.609 - 4.617` | **17.0x** | **1.52x** | `0` |
| `portfolio_return_volatility` (`f64`, two-pass `stdev`) | `0.089` | `43.361` | **`0.494`** | `0.484 - 0.622` | **87.7x** | `5.54x` | `0` |
| `portfolio_vwap_f64` (`int` + `f64`) | `0.058` | `42.872` | **`0.481`** | `0.462 - 0.550` | **89.1x** | `8.28x` | `0` |

### Python Host End-to-End (`portfolio_demo.py` via `tavs_c.dll` Release)

| Workload (`N = 100,000`) | Python Stdlib Reference | Tavs Bytecode VM (from Python) | Tavs Native JIT (from Python) | Speedup vs Python | Exact Parity |
|---|---:|---:|---:|---:|---|
| `portfolio_net_pnl` (`decimal.Decimal`, `ROUND_HALF_EVEN`) | `175.65 ms` | `64.26 ms` | **`3.76 ms`** (`3.64 - 5.05`) | **46.7x** | Bit-for-bit (`$-34,202.4500`) |
| `portfolio_return_volatility` (`statistics.stdev`) | `41.38 ms` | `45.02 ms` | **`0.54 ms`** | **76.4x** | Exact (`rel_tol=1e-12`) |

### Engineering Interpretation & Honest Scope

- **Why `portfolio_net_pnl` Native JIT is within 1.52x of C++:** Fixed-point `dec` arithmetic (`DEC_ADD`/`DEC_SUB`/`DEC_ABS`/`INT_TO_DEC`) executes as inline checked x86-64 instructions while `DEC_MUL` and `DEC_ROUND` invoke compact `extern "C"` 128-bit Half-to-Even helpers compiled with `/O2`. Because the computation is dominated by exact 128-bit decimal arithmetic rather than SIMD-vectorizable float loops, Tavs Native JIT stays close to hand-written C++.
- **Why `f64` loops are ~5.5x–8.3x of C++:** MSVC `/O2` auto-vectorizes the C++ `f64` reference loops with AVX/SSE packed instructions and eliminates bounds checks, whereas Tavs's handwritten x86-64 JIT emits scalar SSE2 instructions with per-element bounds checks (`cmp/jae`), loop-backedge budget checks, and frame-slot loads/stores. Even without register allocation or SIMD vectorization, scalar SSE2 JIT is **87x–89x faster than the bytecode VM** and **76x faster than Python `statistics.stdev`**.
- **Scope:** These microbenchmarks validate numeric kernel throughput and zero-copy embedding overhead for contiguous 8-byte arrays; they do not claim full parity with LLVM/GCC auto-vectorization or represent I/O-bound, multi-threaded, or ultra-low-latency hardware trading systems.

---

## 2. Core VM Workloads (`tavs_bench.exe`, v3.0 Release)

Monotonic clock (`std::chrono::steady_clock`), tracing disabled, checksums verified outside timed regions (1 warmup + 7 runs).

| Workload | Checksum | Compile median (ms) | Load+Verify median (ms) | VM Exec median (ms) | VM Min–Max (ms) | Instructions | M ops/s | GC runs / max pause (ms) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| [sum_loop.tavs](sum_loop.tavs) (`1..1,000,000`) | `500000500000` | `0.0113` | `0.0039` | `163.63` | `160.94 - 166.22` | `13,000,011` | `79.45` | `0 / 0.000` |
| [count_primes.tavs](count_primes.tavs) (`<= 10,000`) | `1229` | `0.0362` | `0.0121` | `15.73` | `15.19 - 16.51` | `1,234,690` | `78.49` | `0 / 0.000` |
| [fib_iter.tavs](fib_iter.tavs) (`fib(28)` x 5,000) | `1589055000` | `0.0315` | `0.0096` | `30.77` | `30.07 - 32.23` | `2,445,011` | `79.47` | `0 / 0.000` |
| [fib_rec.tavs](fib_rec.tavs) (`fib(28)`) | `317811` | `0.0121` | `0.0042` | `151.85` | `149.24 - 160.77` | `10,284,570` | `67.73` | `0 / 0.000` |
| [array_and_gc.tavs](array_and_gc.tavs) (`40 x 100`) | `200000` | `0.0355` | `0.0125` | `1.36` | `1.34 - 1.51` | `113,691` | `83.75` | `5 / 0.001` |

*Note:* Compared to v2.0 (`~91 M ops/s` on `sum_loop`), the v3.0 bytecode VM interpreter trades ~12% scalar dispatch overhead for expanding `Value` to carry `DecValue`/`ViewHandle` and supporting 27 new financial opcodes, while the new **Native x86-64 JIT backend** delivers **17x–89x** higher throughput on numeric kernels.

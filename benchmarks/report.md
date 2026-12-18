# Tavs Benchmark Report (v2.0 vs v1.0 Baseline)

## Environment & Build Configuration

- **OS:** Microsoft Windows NT 10.0.26300.0 (AMD64)
- **CPU:** Intel(R) Core(TM) Ultra 7 155H (22 logical processors)
- **Compiler:** MSVC `19.51.36260` (x64, Visual Studio 18 BuildTools)
- **Build System:** CMake `4.3.1-msvc1` + Ninja `1.13.2`
- **Build Type:** `Release` (`-DCMAKE_BUILD_TYPE=Release`, C++20, `/W4 /permissive- /utf-8`)
- **Runner:** `build\release\tavs_bench.exe` ([bench_runner.cpp](bench_runner.cpp))

## Methodology

- Monotonic clock (`std::chrono::steady_clock`).
- Phases measured independently:
  - **Compile:** `lex` → `parse` → `check_program` → `compile_ast` (+ constant folding / peephole optimizer), 200 repetitions (median).
  - **Load+Verify:** `.tbc` `deserialize_module` + two-phase CFG `verify_module`, 500 repetitions (median).
  - **VM Exec:** pure execution of an already loaded and verified `Module`, tracing disabled, checksum verified *outside* the timed region (1 warmup + 7 measured runs; median and min–max spread reported).

## v2.0 Measured Results

| Workload | Checksum | Compile median (ms) | Load+Verify median (ms) | VM Exec median (ms) | VM Min–Max (ms) | Instructions | M ops/s | GC runs / max pause (ms) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| [sum_loop.tavs](sum_loop.tavs) (`1..1,000,000`) | `500000500000` | `0.0116` | `0.0036` | `142.40` | `141.10 - 146.55` | `13,000,011` | `91.29` | `0 / 0.000` |
| [count_primes.tavs](count_primes.tavs) (`<= 10,000`) | `1229` | `0.0359` | `0.0122` | `14.74` | `13.80 - 15.50` | `1,234,690` | `83.77` | `0 / 0.000` |
| [fib_iter.tavs](fib_iter.tavs) (`fib(28)` x 5,000) | `1589055000` | `0.0270` | `0.0093` | `26.57` | `25.94 - 27.68` | `2,445,011` | `92.02` | `0 / 0.000` |
| [fib_rec.tavs](fib_rec.tavs) (`fib(28)`) | `317811` | `0.0117` | `0.0039` | `138.34` | `136.55 - 139.56` | `10,284,570` | `74.34` | `0 / 0.000` |
| [array_and_gc.tavs](array_and_gc.tavs) (`40 x 100`) | `200000` | `0.0374` | `0.0120` | `1.21` | `1.18 - 1.27` | `113,691` | `94.14` | `2 / 0.002` |

## Optimization Experiment: Flat Pre-Allocated Locals Pool (v2.0 vs v1.0)

- **Hypothesis:** Replacing per-`CALL` `std::vector<std::optional<Value>>` heap allocations with a flat pre-reserved VM locals pool (`locals_values_` + `locals_init_`) will significantly reduce call-heavy execution time (`fib_rec`).
- **Correctness evidence:** All 8 CTest suites (`59` test cases, including 200-program differential AST-oracle tests comparing both `--no-opt` and optimized bytecode) pass identically.
- **Measured before/after comparison:**

| Workload | v1.0 VM median (ms) | v2.0 VM median (ms) | Delta | v1.0 M ops/s | v2.0 M ops/s |
|---|---:|---:|---:|---:|---:|
| `fib_rec (fib(28))` | `154.99` (`151.30 - 158.47`) | `138.34` (`136.55 - 139.56`) | **-10.7% (1.12x faster)** | `66.36` | **`74.34`** |
| `sum_loop (1..1,000,000)` | `136.98` (`134.72 - 138.50`) | `142.40` (`141.10 - 146.55`) | +4.0% | `94.90` | `91.29` |
| `count_primes (<= 10,000)` | `14.17` (`13.20 - 15.80`) | `14.74` (`13.80 - 15.50`) | +4.0% | `87.15` | `83.77` |
| `fib_iter (28 x 5,000)` | `25.80` (`25.18 - 26.83`) | `26.57` (`25.94 - 27.68`) | +3.0% | `94.78` | `92.02` |

- **Explanation & limitations:**
  - `fib_rec` (hundreds of thousands of nested calls) sped up cleanly by **10.7%** with non-overlapping min–max ranges (`151.30–158.47 ms` down to `136.55–139.56 ms`) because `CALL` no longer hits the heap allocator.
  - Non-call-heavy loops (`sum_loop`, `count_primes`, `fib_iter`) saw a modest ~3–4% dispatch cost increase in v2.0 because the dispatch loop gained the debugger-hook check and expanded `Value` + opcode switch table for heap objects (`string`, `array`). Splitting the hot non-debug dispatch loop from the debug-instrumented loop is a clear next micro-optimization if desired.
  - `array_and_gc` executed `113,691` ops including repeated heap allocations and 2 mark-and-sweep GC cycles with a `0.002 ms` max pause.
  - Single-machine laptop timings under standard OS scheduling; re-run `build\release\tavs_bench.exe` to reproduce locally.

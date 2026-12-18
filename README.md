# Tavs

**Tavs** is an original statically typed programming language, optimizing bytecode compiler, `.tbc` v2.0 binary verifier, managed-heap virtual machine with mark-and-sweep GC, and interactive source-level debugger written in C++20.

## Features (v2.0)

- **Language:** Signed 64-bit `int` (pre-operation overflow & div/mod-by-zero checks), `bool`, `string` (escapes, `+` concatenation, value equality, `len`), mutable homogeneous arrays (`int[]`, `bool[]`, `string[]`, `int[][]`, `push`, `pop`, `len`, bounds-checked `a[i]` / `a[i] = v;`), `unit`, optional type annotations (`let a: int[] = [];`), `{ ... }` lexical block shadowing, short-circuit `&&` / `||`, `if`/`else`, `while`, `break`/`continue`, file-scope functions with forward calls & mutual recursion, and `print(...)`.
- **Frontend:** Handwritten ASCII lexer, precedence-based recursive-descent parser with nesting depth cap, explicit `std::unique_ptr` AST, independent two-pass resolver + static type checker + conservative definite-return analyzer, **type-compatible local-slot reuse** across sequential blocks, and **multi-error recovery** across lexing, parsing, and checking.
- **Optimizer:** Safe compile-time constant folding (preserving short-circuit behavior and never eagerly folding trapping division/overflow), redundant `JUMP`-to-next elimination, and constant-pool deduplication — toggleable with `--no-opt`.
- **Bytecode & Verifier (`.tbc` v2.0):** Explicit little-endian binary format (`TBC\0` v2.0) with overflow-safe `ByteReader`, optional debug section, disassembler, and two-phase structural + CFG worklist verifier (validating unreachable code, branch alignment, polymorphic empty-array narrowing, stack height/types at merge points, and definite local initialization).
- **VM & Garbage Collector:** Stack-based interpreter with explicit `CallFrame`s, **flat pre-allocated locals pool** (zero heap allocations per `CALL`), non-moving iterative mark-and-sweep `Heap` with `TempRootGuard` and `--gc-stress` mode, source-aware runtime stack traces, and configurable frame/instruction budgets.
- **Interactive Debugger (`tavs debug`):** Source-line (`break`) and bytecode-offset (`baddr`) breakpoints, line stepping (`step`) and instruction stepping (`stepi`), and inspection of `locals`, `stack`, `backtrace`, `where`, and `heap`.
- **Verification & Benchmarks:** 8 CTest suites (`59` test cases including 200-program differential AST-oracle tests across both `--no-opt` and optimized builds, 1,500 bounded source/binary fuzz cases, GC cycle/stress tests, multi-error tests, and scripted debugger sessions) plus a repeatable Release benchmark suite.

### Planned (Not Implemented)
- Closures / first-class functions, multi-file modules, native FFI, or JIT compilation
- Unicode identifiers / column widths beyond ASCII bytes

## Architecture

```text
  .tavs source
       │
       ▼
  src/frontend/   SourceFile ─▶ Lexer ─▶ Parser (recovery) ─▶ Checker (slot reuse + types) ─▶ Compiler (const fold)
                                                                                                   │
       ┌───────────────────────────────────────────────────────────────────────────────────────────┘
       ▼
  src/bytecode/   Module / Chunk ─▶ Optimizer (peephole) ─▶ Serializer (.tbc v2.0) ─▶ Verifier (CFG) ─▶ Disassembler
       │
       ▼
  src/vm/         Stack VM (flat locals pool, Heap + mark-and-sweep GC, Debugger hook, stack traces)
```

- `src/common/` — `SourceFile`, `SourceSpan`, error categories, diagnostics, and `Status`.
- `src/frontend/` — Lexer, AST, parser (with synchronization recovery), checker (with slot reuse), and compiler (with constant folding).
- `src/bytecode/` — `OpCode`, `Constant`, `Chunk`, `Module`, `optimizer`, `serializer` (`.tbc` v2.0), `verifier`, and `disassemble`.
- `src/vm/` — `Heap` (mark-and-sweep GC), `Value`, UB-free `checked_math.hpp`, `VM`, and `Debugger`.
- `src/cli/` — Thin `tavs` CLI (`run`, `check`, `compile`, `disassemble`, `exec`, `debug`, `demo`).
- `docs/` — [Language Specification](docs/language.md), [Bytecode & `.tbc` Format](docs/bytecode.md), and [Design Decisions](docs/design-decisions.md).
- `examples/` — [arithmetic.tavs](examples/arithmetic.tavs), [variables.tavs](examples/variables.tavs), [control_flow.tavs](examples/control_flow.tavs), [factorial.tavs](examples/factorial.tavs), [strings_and_arrays.tavs](examples/strings_and_arrays.tavs).
- `benchmarks/` — Workloads, `tavs_bench` runner, and [measured v2.0 vs v1.0 report](benchmarks/report.md).

## Build, Test & Run (Windows x64 — MSVC + Ninja)

Verified on Windows x64 with Visual Studio 18 BuildTools (`cl` 19.51), CMake 4.3.1, and Ninja 1.13.2.

Open an **x64 Native Tools Command Prompt for VS** (or initialize MSVC via `vcvars64.bat`), then run from the repository root:

### Debug & Release Builds
```bat
cmake -S . -B build/debug -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/debug
ctest --test-dir build/debug --output-on-failure

cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/release
ctest --test-dir build/release --output-on-failure
build\release\tavs_bench.exe
```

### CLI Commands
```bat
build\release\tavs.exe check examples\strings_and_arrays.tavs
build\release\tavs.exe run examples\strings_and_arrays.tavs
build\release\tavs.exe run examples\strings_and_arrays.tavs --gc-stress
build\release\tavs.exe compile examples\factorial.tavs -o build\release\factorial.tbc
build\release\tavs.exe disassemble build\release\factorial.tbc
build\release\tavs.exe exec build\release\factorial.tbc
build\release\tavs.exe debug examples\factorial.tavs
build\release\tavs.exe demo --disasm --trace
```

## Example (`examples/strings_and_arrays.tavs`)

```text
fn join_words(words: string[]) -> string {
    let out = "";
    let i = 0;
    while i < len(words) {
        if i > 0 {
            out = out + " ";
        }
        out = out + words[i];
        i = i + 1;
    }
    return out;
}

let words = ["Tavs", "v2.0", "has", "GC"];
push(words, "arrays!");
print(join_words(words));
print(len(words));
```

Output (`tavs run examples\strings_and_arrays.tavs`):
```text
Tavs v2.0 has GC arrays!
5
[1, 9, 25, 49]
49
[1, 9, 25]
```

## Performance Highlights (Release, Windows x64)

Measured on Intel Core Ultra 7 155H, MSVC 19.51 — full methodology, compile/verify timings, and v1.0 vs v2.0 optimization analysis in [benchmarks/report.md](benchmarks/report.md):

| Workload | v1.0 median (ms) | v2.0 median (ms) | v2.0 Throughput (M ops/s) | GC pauses |
|---|---:|---:|---:|---:|
| `fib_rec (fib(28))` | `154.99` | **`138.34`** (-10.7%) | `74.34` | `0` |
| `sum_loop (1..1,000,000)` | `136.98` | `142.40` | `91.29` | `0` |
| `count_primes (<= 10,000)` | `14.17` | `14.74` | `83.77` | `0` |
| `fib_iter (28 x 5,000)` | `25.80` | `26.57` | `92.02` | `0` |
| `array_and_gc (40 x 100)` | — | `1.21` | `94.14` | `2` (`0.002 ms` max) |

## References & Credits
Designed and implemented from scratch in C++20 for Tavs, informed by architectural concepts from:
- *The Java Virtual Machine Specification, Chapter 2* (runtime frames, local variable arrays, operand stacks)
- *Crafting Interpreters* by Robert Nystrom (bytecode chunk layout, stack VM, and mark-and-sweep GC concepts)
- Official CMake documentation

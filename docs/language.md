# Tavs Language Specification (v3.0 — Financial Computing)

## 1. Overview

Tavs is a statically typed procedural programming language designed for embedded financial computing and numerical workloads. It compiles to verified `.tbc` v3.0 bytecode executed either by a stack-based bytecode VM (with mark-and-sweep GC) or by an in-memory x86-64 W^X native JIT backend, and embeds into C++ and Python hosts via a versioned C ABI (`tavs_c`).

## 2. Lexical Structure

- **Encoding:** ASCII source text. Lines and byte columns are 1-based.
- **Comments:** `//` line comments.
- **Identifiers:** `[A-Za-z_][A-Za-z0-9_]*`. Keywords are reserved.
- **Keywords:** `fn`, `let`, `print`, `return`, `if`, `else`, `while`, `break`, `continue`, `true`, `false`, `int`, `bool`, `string`, `unit`, `dec`, `f64`, `view`, `export`, `import`.
- **Attributes:** `@noalloc` (placed on function declarations, before or after `export`).
- **Literals:**
  - `int`: `[0-9]+` (signed 64-bit; unary `-` on literal accepts `-9223372036854775808`).
  - `dec`: `[0-9]+(\.[0-9]{1,4})?d` (exact fixed-point decimal with scale `4`, stored as signed 64-bit integer scaled by `10,000`; >4 fractional digits or out-of-range literals are compile-time errors).
  - `f64`: `[0-9]+\.[0-9]+([eE][+-]?[0-9]+)?` or `[0-9]+[eE][+-]?[0-9]+` (finite IEEE-754 binary64).
  - `string`: double-quoted `"..."` supporting `\n`, `\r`, `\t`, `\\`, `\"`.

## 3. Types and Financial Numeric Contract

| Type | Representation | Equality | Notes |
|---|---|---|---|
| `int` | Signed 64-bit integer | Value | Pre-checked overflow & div/mod-by-zero traps |
| `dec` | Signed 64-bit fixed-point (scale `4`, raw = `value * 10,000`) | Value | Checked `+`, `-`, `*`, `/`, unary `-`, `dec_abs`, `dec_round`; 128-bit intermediate `*` and `/` with **IEEE Round Half-to-Even (Banker's Rounding)** |
| `f64` | IEEE-754 binary64 double | IEEE-754 (`NaN != NaN`, `-0.0 == +0.0`) | Intended for statistics, volatility, and numerical modeling |
| `bool` | `true`, `false` | Value | Required for conditions and `!`, `&&`, `\|\|` |
| `string` | Immutable GC heap string | Value | `+` concatenation, `len(s)` |
| `T[]` | Mutable homogeneous GC heap array (max depth 16) | Reference | `a[i]`, `a[i] = v;`, `len`, `push`, `pop` |
| `view<T>` | Immutable zero-copy borrowed host buffer (`T` in `{int, dec, f64}`) | Not comparable | Bounds-checked `v[i]` and `len(v)`; cannot be mutated, returned, or stored in heap arrays; invalidated immediately on host-call return |
| `unit` | Function return type only | — | Not allowed for variables, parameters, arrays, or value expressions |

### Strict Numeric Rules
- **No implicit mixing or coercion:** `int + dec`, `dec + f64`, `int + f64`, `1.0d == 1`, and `1.0 < 1` are all **compile-time type errors**.
- **Explicit conversions only:**
  - `dec_from_int(n: int) -> dec` (checked overflow)
  - `dec_round(x: dec, places: int) -> dec` (`0 <= places <= 4`, IEEE Half-to-Even)
  - `dec_abs(x: dec) -> dec` (checked overflow on `MIN`)
  - `dec_to_f64(x: dec) -> f64`
  - `f64_to_dec(x: f64) -> dec` (checked Half-to-Even; rejects `NaN`, `Inf`, and out-of-range)
  - `int_to_f64(n: int) -> f64`
  - `f64_to_int(x: f64) -> int` (checked truncation toward zero; rejects `NaN`, `Inf`, and out-of-range)
  - `f64_sqrt(x: f64) -> f64`

## 4. Zero-Copy Borrowed Views (`view<T>`)

- Allowed element types: `view<int>`, `view<dec>`, `view<f64>` (contiguous 8-byte aligned elements).
- Views are **borrowed** from C++/Python hosts for the duration of a single `tavs_call` invocation.
- Safety invariants enforced across Checker, Verifier, and Runtime:
  1. Read-only (`v[i] = x;` is a compile-time error).
  2. Non-escaping (cannot be returned from functions or placed in heap arrays `T[]`).
  3. Bounds-checked on every read in both Bytecode VM and Native x86-64 JIT.
  4. Never freed by Tavs GC; call-epoch invalidated immediately when the host call returns.

## 5. `@noalloc` Guarantee & Scope

Functions annotated with `@noalloc` (e.g. `export @noalloc fn portfolio_net_pnl(...) -> dec`) are enforced at **three layers**:
1. **Static Type Checker:** Rejects string literals, string concatenation (`+`), array literals, `push(...)`, and calls to any function not itself annotated `@noalloc` (transitive closure).
2. **Bytecode Verifier:** Rejects `CONST string`, `CONCAT`, `NEW_ARRAY`, `ARRAY_PUSH`, and `CALL` to any non-`@noalloc` callee.
3. **VM Runtime:** Tracks active `noalloc_depth` and traps immediately if any VM heap allocation is attempted.

> **Important Scope Clarification:** `@noalloc` guarantees **zero Tavs VM-managed heap allocations and zero GC triggers** during execution of that function and its callees. It does **not** control allocations made by the host application, Python interpreter, or OS kernel outside the Tavs runtime call.

## 6. Modules, `export`, and `import`

- File-scope `import "relative/path.tavs";` declarations load functions from relative `.tavs` files with cycle detection and diamond deduplication. Imported paths are recorded in `ModuleMetadata::dependencies` inside `.tbc` v3.0 files.
- `export fn ...` marks a function visible to embedded hosts (`tavs_call`). Non-exported functions remain private to the module and cannot be called across the C ABI. Exported names survive `--strip-debug`.

## 7. Control Flow, Operators, and Built-ins

- Precedence (lowest to highest): `\|\|`, `&&`, `== !=`, `< <= > >=`, `+ -`, `* / %`, unary `- !`, postfix `[i]`, calls/literals/`(expr)`.
- Built-ins: `len`, `push`, `pop`, `dec_from_int`, `dec_round`, `dec_abs`, `dec_to_f64`, `f64_to_dec`, `int_to_f64`, `f64_to_int`, `f64_sqrt`.
- `if`/`else`, `while`, `break`, `continue`, `{ ... }` lexical shadowing with type-compatible local slot reuse, conservative definite-return checking, and multi-error recovery.

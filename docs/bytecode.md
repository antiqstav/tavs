# Tavs Bytecode, `.tbc` v3.0 Format & Native JIT Contract

## 1. Instruction Set (v3.0)

All opcodes occupy **1 byte**. Multi-byte operands are **little-endian**. Branch targets are **32-bit unsigned absolute byte offsets** within the current function's `code` array.

### Core & Heap Opcodes (`0x01`–`0x1F`)
| Opcode | Hex | Operand(s) | Stack Effect | Semantics |
|---|---|---|---|---|
| `CONST` | `0x01` | `u16` idx | `0 -> 1` | Push scalar (`int`/`bool`/`dec`/`f64`) or allocate `ObjString` |
| `ADD`/`SUB`/`MUL`/`DIV`/`MOD` | `0x02`–`0x06` | — | `2 -> 1` | Checked `int64` arithmetic |
| `NEG` | `0x07` | — | `1 -> 1` | Checked `int64` negation |
| `POP` | `0x08` | — | `1 -> 0` | Discard top operand |
| `PRINT` | `0x09` | — | `1 -> 0` | Print value + `\n` |
| `HALT` | `0x0A` | — | `0 -> 0` | Terminate `<entry>` frame (empty stack required) |
| `LOAD_LOCAL` / `STORE_LOCAL` | `0x0B`–`0x0C` | `u16` slot | `0->1` / `1->0` | Access frame local slot |
| `EQ` / `NE` | `0x0D`–`0x0E` | — | `2 -> 1` | Matching-type equality (IEEE-754 for `f64`; views rejected) |
| `LT` / `LE` / `GT` / `GE` | `0x0F`–`0x12` | — | `2 -> 1` | Signed `int64` comparisons |
| `NOT` | `0x13` | — | `1 -> 1` | `bool` negation |
| `JUMP` / `JUMP_IF_FALSE` | `0x14`–`0x15` | `u32` target | `0->0` / `1->0` | Unconditional / conditional jump (`JUMP_IF_FALSE` pops on both paths) |
| `CALL` | `0x16` | `u16` fn_idx | `arity -> 0/1` | Invoke callee function |
| `RET_VALUE` / `RET_VOID` | `0x17`–`0x18` | — | `1->0` / `0->0` | Return from user function |
| `CONCAT` | `0x19` | — | `2 -> 1` | `string + string -> string` (forbidden in `@noalloc`) |
| `NEW_ARRAY` | `0x1A` | `u16` count | `count -> 1` | Allocate `ObjArray` (forbidden in `@noalloc`) |
| `ARRAY_GET` / `ARRAY_SET` | `0x1B`–`0x1C` | — | `2->1` / `3->0` | Bounds-checked heap array read/write |
| `ARRAY_PUSH` / `ARRAY_POP` | `0x1D`–`0x1E` | — | `2->0` / `1->1` | Append (`@noalloc`-forbidden) / pop |
| `LEN` | `0x1F` | — | `1 -> 1` | Length of `string`, `T[]`, or `view<T>` as `int` |

### Financial & Zero-Copy Opcodes (`0x20`–`0x3A`)
| Opcode | Hex | Operand(s) | Stack Effect | Semantics |
|---|---|---|---|---|
| `DEC_ADD` / `DEC_SUB` | `0x20`–`0x21` | — | `2 -> 1` | Checked scale-4 `dec` addition / subtraction |
| `DEC_MUL` / `DEC_DIV` | `0x22`–`0x23` | — | `2 -> 1` | Portable 128-bit intermediate `dec` `*` / `/` with **Half-to-Even** rounding |
| `DEC_NEG` / `DEC_ABS` | `0x24`–`0x25` | — | `1 -> 1` | Checked `dec` negation / absolute value |
| `DEC_ROUND` | `0x26` | — | `2 -> 1` | `(dec val, int places) -> dec` (`0..4`, Half-to-Even) |
| `DEC_LT`/`LE`/`GT`/`GE` | `0x27`–`0x2A` | — | `2 -> 1` | Ordered `dec` comparisons -> `bool` |
| `INT_TO_DEC` | `0x2B` | — | `1 -> 1` | Checked `int * 10000 -> dec` |
| `F64_ADD`/`SUB`/`MUL`/`DIV` | `0x2C`–`0x2F` | — | `2 -> 1` | IEEE-754 binary64 arithmetic |
| `F64_NEG` / `F64_SQRT` | `0x30`–`0x31` | — | `1 -> 1` | IEEE-754 negation / square root |
| `F64_LT`/`LE`/`GT`/`GE` | `0x32`–`0x35` | — | `2 -> 1` | IEEE-754 ordered comparisons (`NaN` -> `false`) |
| `INT_TO_F64` | `0x36` | — | `1 -> 1` | `int -> f64` |
| `F64_TO_INT` | `0x37` | — | `1 -> 1` | Checked `f64 -> int` (traps on `NaN`/`Inf`/range) |
| `DEC_TO_F64` | `0x38` | — | `1 -> 1` | `dec -> f64` (`raw / 10000.0`) |
| `F64_TO_DEC` | `0x39` | — | `1 -> 1` | Checked Half-to-Even `f64 -> dec` (traps on `NaN`/`Inf`/range) |
| `VIEW_GET` | `0x3A` | — | `2 -> 1` | `(view<T>, int index) -> T` (bounds-checked zero-copy read) |

---

## 2. Binary `.tbc` File Format (Version 3.0)

All multi-byte fields are **little-endian**. Versions `1.0` and `2.0` are cleanly rejected by the v3.0 loader.

### Header (16 bytes)
| Offset | Width | Field | Contract |
|---|---|---|---|
| `0` | 4 bytes | `magic` | `'T', 'B', 'C', '\0'` |
| `4` | `u16` | `version_major` | Must be `3` |
| `6` | `u16` | `version_minor` | Must be `0` |
| `8` | `u32` | `flags` | Bit `0` (`0x1`): debug section present; unknown bits rejected |
| `12` | `u16` | `entry_function` | Must be `< function_count` |
| `14` | `u16` | `reserved` | Must be `0` |

### Module Reproducibility Metadata (v3.0)
- `compiler_version`: string (`u32` len `<= 64` + UTF-8 bytes, e.g. `"3.0.0"`).
- `dec_scale`: `u32` (must equal `10000`; mismatched scales rejected on load).
- `rounding_mode`: `u8` (must equal `1` = `HalfEven`; unknown modes rejected).
- `dependency_count`: `u32` (`<= 1024`) followed by `dependency_count` sanitized logical dependency strings.

### Type Encoding (3 bytes per type)
- `base_tag` (`u8`): `0x00 = int`, `0x01 = bool`, `0x02 = unit`, `0x03 = string`, `0x04 = dec`, `0x05 = f64`.
- `array_depth` (`u8`): `0..16`.
- `is_view` (`u8`): `0` or `1` (`1` requires `array_depth == 0` and `base_tag` in `{int, dec, f64}`; disallowed on function return types).

### Function Table
- `function_count` (`u32`, `1..65536`).
- Per function:
  - `fn_flags` (`u8`): bit `0` = `is_exported`, bit `1` = `is_noalloc`; unknown bits rejected.
  - If `is_exported`: `export_name` string (`u32` len `1..1024` + bytes) — preserved even when `--strip-debug` is enabled!
  - `return_type` (3 bytes, cannot be `view<T>`).
  - `param_count` (`u32`), `local_count` (`u32`, `<= 65536`), `local_types` (`local_count * 3` bytes).
  - `constant_count` (`u32`, `<= 65536`) + constants:
    - `0x00`: `int` (8-byte LE `int64`)
    - `0x01`: `bool` (`0x00` or `0x01`)
    - `0x02`: `string` (`u32` len `<= 4 MiB` + bytes)
    - `0x03`: `dec` (8-byte LE scaled `int64`)
    - `0x04`: `f64` (8-byte LE IEEE-754 `uint64` bit pattern)
  - `code_length` (`u32`, `1..16 MiB`) + raw bytecode.

### Optional Debug Section (`flags & 0x1`)
- `source_name` (sanitized relative path) + per-function `(name, span_count, spans[])`. Exported debug names must match `export_name`. Trailing bytes are rejected. Max file size: **32 MiB**.

---

## 3. Verifier & Native x86-64 JIT Contract

1. **Verifier (`verify_module`)** checks metadata (`dec_scale == 10000`, `HalfEven`), non-escaping view return/array rules, structural validity of all bytes (including unreachable code), `@noalloc` opcode and call-target closure, and CFG fixed-point stack types & definite local initialization.
2. **Native x86-64 JIT (`src/native/jit_x64.cpp`)** compiles verified numeric functions (`int`, `dec`, `f64`, `bool`, `view<int|dec|f64>`, `unit`, including JIT-to-JIT `CALL`) into a single W^X executable region (`VirtualAlloc(PAGE_READWRITE)` → `VirtualProtect(PAGE_EXECUTE_READ)` on Windows; `mmap`/`mprotect` on Linux x86-64).
   - Preserves checked integer/decimal overflow (`jo`), division-by-zero, `INT64_MIN / -1`, IEEE-754 `NaN` comparisons (`ucomisd`), bounds-checked `VIEW_GET` (`cmp/jae`), exact 128-bit Half-to-Even `dec` mul/div/round, frame depth caps, and loop-backedge instruction budgets.
   - Non-eligible functions (strings, heap arrays, `PRINT`) automatically execute in the bytecode VM under `TAVS_EXEC_AUTO`.

# Tavs Bytecode & `.tbc` Binary Specification (v2.0)

## 1. Instruction Set

All opcodes occupy **1 byte**. Multi-byte operands are **little-endian**. Branch targets are **32-bit unsigned absolute byte offsets** within the current function's `code` array.

| Opcode | Hex | Operand(s) | Stack Effect | Semantics |
|---|---|---|---|---|
| `CONST` | `0x01` | `u16` const_idx | `0 -> 1` | Push scalar constant or allocate managed `ObjString` |
| `ADD` | `0x02` | — | `2 -> 1` | Checked `int64` `left + right` |
| `SUB` | `0x03` | — | `2 -> 1` | Checked `int64` `left - right` |
| `MUL` | `0x04` | — | `2 -> 1` | Checked `int64` `left * right` |
| `DIV` | `0x05` | — | `2 -> 1` | Checked `int64` `left / right` (trunc toward 0) |
| `MOD` | `0x06` | — | `2 -> 1` | Checked `int64` `left % right` |
| `NEG` | `0x07` | — | `1 -> 1` | Checked `int64` `-operand` |
| `POP` | `0x08` | — | `1 -> 0` | Discard top value |
| `PRINT` | `0x09` | — | `1 -> 0` | Pop `int`/`bool`/`string`/`array` and print + `\n` |
| `HALT` | `0x0A` | — | `0 -> 0` | Terminate root entry frame (empty stack required) |
| `LOAD_LOCAL` | `0x0B` | `u16` slot | `0 -> 1` | Push `locals[slot]` (must be initialized) |
| `STORE_LOCAL` | `0x0C` | `u16` slot | `1 -> 0` | Pop into `locals[slot]` |
| `EQ` | `0x0D` | — | `2 -> 1` | Matching-type equality (value for int/bool/string; ref for array) |
| `NE` | `0x0E` | — | `2 -> 1` | Matching-type inequality |
| `LT` | `0x0F` | — | `2 -> 1` | `int` `left < right` (`bool`) |
| `LE` | `0x10` | — | `2 -> 1` | `int` `left <= right` (`bool`) |
| `GT` | `0x11` | — | `2 -> 1` | `int` `left > right` (`bool`) |
| `GE` | `0x12` | — | `2 -> 1` | `int` `left >= right` (`bool`) |
| `NOT` | `0x13` | — | `1 -> 1` | `bool` `!operand` |
| `JUMP` | `0x14` | `u32` target | `0 -> 0` | Set `ip = target` |
| `JUMP_IF_FALSE` | `0x15` | `u32` target | `1 -> 0` | Pop `bool` on **both** paths; jump if `false` |
| `CALL` | `0x16` | `u16` fn_idx | `arity -> 0/1` | Pop arguments in source order into callee frame |
| `RET_VALUE` | `0x17` | — | `1 -> 0` | Pop frame (1 value above `stack_base`), push to caller |
| `RET_VOID` | `0x18` | — | `0 -> 0` | Pop frame (0 values above `stack_base`) |
| `CONCAT` | `0x19` | — | `2 -> 1` | Pop two `string`s, allocate concatenated `ObjString` |
| `NEW_ARRAY` | `0x1A` | `u16` count | `count -> 1` | Pop `count` elements in order, allocate `ObjArray` |
| `ARRAY_GET` | `0x1B` | — | `2 -> 1` | Pop `int` index and `array`; bounds-checked read |
| `ARRAY_SET` | `0x1C` | — | `3 -> 0` | Pop `value`, `int` index, `array`; bounds-checked write |
| `ARRAY_PUSH` | `0x1D` | — | `2 -> 0` | Pop `value` and `array`; append to `array` |
| `ARRAY_POP` | `0x1E` | — | `1 -> 1` | Pop `array`; remove & push last element (traps if empty) |
| `LEN` | `0x1F` | — | `1 -> 1` | Pop `string` or `array`; push `int64` length |

## 2. Binary `.tbc` File Format (Version 2.0)

All multi-byte fields are **little-endian**. Version `2.0` is incompatible with `1.0` (rejected cleanly by the loader).

### Header (16 bytes)
| Offset | Width | Field | Contract |
|---|---|---|---|
| `0` | 4 bytes | `magic` | Exact ASCII bytes `'T', 'B', 'C', '\0'` (`54 42 43 00`) |
| `4` | `u16` | `version_major` | Must be `2` |
| `6` | `u16` | `version_minor` | Must be `0` |
| `8` | `u32` | `flags` | Bit `0` (`0x1`): debug section present. Unknown bits rejected. |
| `12` | `u16` | `entry_function` | Must be `< function_count` |
| `14` | `u16` | `reserved` | Must be `0` |

### Type Encoding (2 bytes per type)
- `base_tag` (`u8`): `0x00 = int`, `0x01 = bool`, `0x02 = unit`, `0x03 = string`.
- `array_depth` (`u8`): `0..16` (`unit` must have `array_depth == 0`).

### Function Table
- `function_count` (`u32`): `1 <= count <= 65536`.
- For each function:
  - `return_type` (`2 bytes`).
  - `param_count` (`u32`, `<= local_count`), `local_count` (`u32`, `<= 65536`).
  - `local_types` (`local_count * 2` bytes; `unit` rejected; `[0..param_count-1]` are parameter types).
  - `constant_count` (`u32`, `<= 65536`).
  - Constants: 1-byte tag (`0x00 = int` + 8-byte little-endian two's complement; `0x01 = bool` + 1 byte `0x00`/`0x01`; `0x02 = string` + `u32` length `<= 4 MiB` + bytes).
  - `code_length` (`u32`, `1..16 MiB`) + `code` bytes.

### Optional Debug Section (`flags & 0x1`)
- `source_name` (`u32` len `<= 4096` + bytes; absolute paths stripped on write).
- Per function: `name` (`u32` len `<= 1024` + bytes) + `span_count` (`u32`, `<= code_length`) repeated `(bytecode_offset: u32, source_offset: u32, source_length: u32)` with strictly increasing `bytecode_offset`.
- Trailing bytes past the final section are rejected. File size cap: **32 MiB**.

## 3. Verifier Contract (`verify_module`)

1. **Structural pass (all bytes, including unreachable code):** checks counts, valid opcodes, non-truncated operands, in-bounds constant/local/function indices, no direct calls to `<entry>`, and valid instruction-start branch targets.
2. **CFG worklist fixed point:** verifies exact operand stack height (cap `4096`), concrete and polymorphic empty-array (`NEW_ARRAY 0`) type unification across merge points, definite local initialization, call signatures, return rules, `HALT` in `<entry>` only, and no fallthrough off the end of bytecode.

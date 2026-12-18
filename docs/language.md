# Tavs Language Specification (v2.0)

## 1. Overview

Tavs is a statically typed procedural programming language targeting a stack-based bytecode virtual machine with a managed heap and mark-and-sweep garbage collector. Programs consist of file-scope function declarations and top-level statements (compiled into a synthetic, non-callable `<entry>` function).

## 2. Lexical Structure

- **Encoding:** ASCII source text. Lines and byte columns are 1-based.
- **Whitespace:** Space, tab (`\t`), carriage return (`\r`), and newline (`\n`).
- **Comments:** `//` line comments run until the next `\n` or end of file.
- **Identifiers:** `[A-Za-z_][A-Za-z0-9_]*`. Keywords are reserved.
- **Keywords:** `fn`, `let`, `print`, `return`, `if`, `else`, `while`, `break`, `continue`, `true`, `false`, `int`, `bool`, `string`, `unit`.
- **Integer literals:** Decimal digits `[0-9]+`, range-checked at compile time against signed 64-bit bounds. Unary `-` applied directly to an integer literal accepts `-9223372036854775808` (`INT64_MIN`).
- **String literals:** Double-quoted `"..."` strings supporting escapes `\n`, `\r`, `\t`, `\\`, and `\"`.

## 3. Types and Values

| Type | Values | Equality | Notes |
|---|---|---|---|
| `int` | Signed 64-bit two's-complement integers | Value | Pre-checked overflow & div/mod-by-zero traps |
| `bool` | `true`, `false` | Value | Required for `if`/`while`, `!`, `&&`, `\|\|` |
| `string` | Immutable heap-allocated byte strings | Value | Supports `+` concatenation and `len(s)` |
| `T[]` | Mutable homogeneous heap arrays (nesting up to depth 16) | Reference | Indexing `a[i]`, mutation `a[i] = v;`, `len`, `push`, `pop` |
| `unit` | Function return type only | — | Not allowed for variables, parameters, arrays, or value expressions |

There are **no implicit conversions** between types.

## 4. Variables, Lexical Scope, and Slot Reuse

- `let name = expr;` infers a fixed type from `expr`.
- Optional explicit annotations (`let name: Type = expr;`) are supported and required when initializing an empty array literal (`let nums: int[] = [];`).
- Initializers are checked **before** `name` enters scope (`let x = x + 1;` refers to an outer `x` if one exists, or fails otherwise).
- Inner `{ ... }` blocks may shadow outer variables. Sequential sibling blocks reuse dead local slots of the **exact same `Type`** to keep frame sizes compact.
- Assignment (`name = expr;`) and element assignment (`arr[i] = expr;`) are statements, not expressions.
- Top-level variables belong to `<entry>` and are not accessible from declared functions.

## 5. Operators, Built-ins, and Evaluation Order

Operands and arguments evaluate strictly **left to right**.

Precedence (lowest to highest):
1. `\|\|` (left, short-circuit, `bool`)
2. `&&` (left, short-circuit, `bool`)
3. `==`, `!=` (left, matching non-`unit` types → `bool`)
4. `<`, `<=`, `>`, `>=` (left, `int` → `bool`)
5. `+`, `-` (left; `+` accepts `int,int` or `string,string`; `-` accepts `int,int`)
6. `*`, `/`, `%` (left, `int` → `int`; `/` truncates toward zero)
7. unary `-`, `!` (right)
8. postfix indexing `expr[index]` (left; bounds-checked at runtime)
9. calls `name(args...)`, literals (`int`, `bool`, `string`, `[e1, e2, ...]`), identifiers, `(expr)`

### Built-in Operations
- `len(x)` — accepts `string` or any `T[]`, returns `int`.
- `push(arr, val)` — appends `val: T` to `arr: T[]`, returns `unit`.
- `pop(arr)` — removes and returns the last element of `arr: T[]` (runtime error if empty).
- `print(expr);` — prints any `int`, `bool`, `string`, or `T[]` followed by `\n`.

Built-in names `len`, `push`, and `pop` cannot be redefined as user functions.

## 6. Control Flow, Functions, and Error Recovery

- `if cond { ... }`, `if cond { ... } else { ... }`, and `while cond { ... }` require braces and a `bool` condition.
- `break;` and `continue;` are valid inside `while` loops and target the innermost enclosing loop.
- File-scope `fn name(p: Type, ...) -> RetType { ... }` declarations support forward calls and mutual recursion via two-pass signature collection.
- Non-`unit` functions require conservative definite-return satisfaction; `unit` functions return via `return;` or implicitly at `}`.
- The lexer, parser, and checker recover across independent errors and report multiple diagnostics per run (capped at 20 per phase).

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace tavs {

// Explicit numeric opcode assignments (1-byte opcode encoding).
// Frozen for Tavs bytecode format v3.0.
enum class OpCode : std::uint8_t {
    CONST         = 0x01, // 2-byte little-endian uint16_t constant index
    ADD           = 0x02,
    SUB           = 0x03,
    MUL           = 0x04,
    DIV           = 0x05,
    MOD           = 0x06,
    NEG           = 0x07,
    POP           = 0x08,
    PRINT         = 0x09,
    HALT          = 0x0A,
    LOAD_LOCAL    = 0x0B, // 2-byte little-endian uint16_t local slot index
    STORE_LOCAL   = 0x0C, // 2-byte little-endian uint16_t local slot index
    EQ            = 0x0D,
    NE            = 0x0E,
    LT            = 0x0F,
    LE            = 0x10,
    GT            = 0x11,
    GE            = 0x12,
    NOT           = 0x13,
    JUMP          = 0x14, // 4-byte little-endian uint32_t absolute byte offset
    JUMP_IF_FALSE = 0x15, // 4-byte little-endian uint32_t absolute byte offset
    CALL          = 0x16, // 2-byte little-endian uint16_t function index
    RET_VALUE     = 0x17,
    RET_VOID      = 0x18,
    CONCAT        = 0x19, // string + string -> string
    NEW_ARRAY     = 0x1A, // 2-byte little-endian uint16_t initial element count
    ARRAY_GET     = 0x1B, // (array, int index) -> element
    ARRAY_SET     = 0x1C, // (array, int index, value) -> ()
    ARRAY_PUSH    = 0x1D, // (array, value) -> ()
    ARRAY_POP     = 0x1E, // (array) -> popped element
    LEN           = 0x1F, // (string | array | view) -> int length

    // v3.0 Financial Computing & Numeric Opcodes
    DEC_ADD       = 0x20, // (dec, dec) -> dec (checked)
    DEC_SUB       = 0x21, // (dec, dec) -> dec (checked)
    DEC_MUL       = 0x22, // (dec, dec) -> dec (128-bit Half-to-Even)
    DEC_DIV       = 0x23, // (dec, dec) -> dec (128-bit Half-to-Even)
    DEC_NEG       = 0x24, // (dec) -> dec (checked)
    DEC_ABS       = 0x25, // (dec) -> dec (checked)
    DEC_ROUND     = 0x26, // (dec, int places) -> dec (Half-to-Even)
    DEC_LT        = 0x27, // (dec, dec) -> bool
    DEC_LE        = 0x28, // (dec, dec) -> bool
    DEC_GT        = 0x29, // (dec, dec) -> bool
    DEC_GE        = 0x2A, // (dec, dec) -> bool
    INT_TO_DEC    = 0x2B, // (int) -> dec (checked)

    F64_ADD       = 0x2C, // (f64, f64) -> f64
    F64_SUB       = 0x2D, // (f64, f64) -> f64
    F64_MUL       = 0x2E, // (f64, f64) -> f64
    F64_DIV       = 0x2F, // (f64, f64) -> f64
    F64_NEG       = 0x30, // (f64) -> f64
    F64_SQRT      = 0x31, // (f64) -> f64
    F64_LT        = 0x32, // (f64, f64) -> bool
    F64_LE        = 0x33, // (f64, f64) -> bool
    F64_GT        = 0x34, // (f64, f64) -> bool
    F64_GE        = 0x35, // (f64, f64) -> bool
    INT_TO_F64    = 0x36, // (int) -> f64
    F64_TO_INT    = 0x37, // (f64) -> int (checked trunc)
    DEC_TO_F64    = 0x38, // (dec) -> f64
    F64_TO_DEC    = 0x39, // (f64) -> dec (checked Half-to-Even)

    VIEW_GET      = 0x3A, // (view<T>, int index) -> T (bounds-checked zero-copy read)
};

[[nodiscard]] std::optional<OpCode> decode_opcode(std::uint8_t byte) noexcept;
[[nodiscard]] std::string_view opcode_name(OpCode op) noexcept;
[[nodiscard]] std::size_t operand_byte_width(OpCode op) noexcept;

} // namespace tavs

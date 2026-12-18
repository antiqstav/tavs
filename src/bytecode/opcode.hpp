#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace tavs {

// Explicit numeric opcode assignments (1-byte opcode encoding).
// Frozen for Tavs bytecode format v2.0.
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
    LEN           = 0x1F, // (string | array) -> int length
};

[[nodiscard]] std::optional<OpCode> decode_opcode(std::uint8_t byte) noexcept;
[[nodiscard]] std::string_view opcode_name(OpCode op) noexcept;
[[nodiscard]] std::size_t operand_byte_width(OpCode op) noexcept;

} // namespace tavs

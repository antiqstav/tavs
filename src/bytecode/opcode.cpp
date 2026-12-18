#include "bytecode/opcode.hpp"

namespace tavs {

std::optional<OpCode> decode_opcode(std::uint8_t byte) noexcept {
    switch (byte) {
        case static_cast<std::uint8_t>(OpCode::CONST):         return OpCode::CONST;
        case static_cast<std::uint8_t>(OpCode::ADD):           return OpCode::ADD;
        case static_cast<std::uint8_t>(OpCode::SUB):           return OpCode::SUB;
        case static_cast<std::uint8_t>(OpCode::MUL):           return OpCode::MUL;
        case static_cast<std::uint8_t>(OpCode::DIV):           return OpCode::DIV;
        case static_cast<std::uint8_t>(OpCode::MOD):           return OpCode::MOD;
        case static_cast<std::uint8_t>(OpCode::NEG):           return OpCode::NEG;
        case static_cast<std::uint8_t>(OpCode::POP):           return OpCode::POP;
        case static_cast<std::uint8_t>(OpCode::PRINT):         return OpCode::PRINT;
        case static_cast<std::uint8_t>(OpCode::HALT):          return OpCode::HALT;
        case static_cast<std::uint8_t>(OpCode::LOAD_LOCAL):    return OpCode::LOAD_LOCAL;
        case static_cast<std::uint8_t>(OpCode::STORE_LOCAL):   return OpCode::STORE_LOCAL;
        case static_cast<std::uint8_t>(OpCode::EQ):            return OpCode::EQ;
        case static_cast<std::uint8_t>(OpCode::NE):            return OpCode::NE;
        case static_cast<std::uint8_t>(OpCode::LT):            return OpCode::LT;
        case static_cast<std::uint8_t>(OpCode::LE):            return OpCode::LE;
        case static_cast<std::uint8_t>(OpCode::GT):            return OpCode::GT;
        case static_cast<std::uint8_t>(OpCode::GE):            return OpCode::GE;
        case static_cast<std::uint8_t>(OpCode::NOT):           return OpCode::NOT;
        case static_cast<std::uint8_t>(OpCode::JUMP):          return OpCode::JUMP;
        case static_cast<std::uint8_t>(OpCode::JUMP_IF_FALSE): return OpCode::JUMP_IF_FALSE;
        case static_cast<std::uint8_t>(OpCode::CALL):          return OpCode::CALL;
        case static_cast<std::uint8_t>(OpCode::RET_VALUE):     return OpCode::RET_VALUE;
        case static_cast<std::uint8_t>(OpCode::RET_VOID):      return OpCode::RET_VOID;
        case static_cast<std::uint8_t>(OpCode::CONCAT):        return OpCode::CONCAT;
        case static_cast<std::uint8_t>(OpCode::NEW_ARRAY):     return OpCode::NEW_ARRAY;
        case static_cast<std::uint8_t>(OpCode::ARRAY_GET):     return OpCode::ARRAY_GET;
        case static_cast<std::uint8_t>(OpCode::ARRAY_SET):     return OpCode::ARRAY_SET;
        case static_cast<std::uint8_t>(OpCode::ARRAY_PUSH):    return OpCode::ARRAY_PUSH;
        case static_cast<std::uint8_t>(OpCode::ARRAY_POP):     return OpCode::ARRAY_POP;
        case static_cast<std::uint8_t>(OpCode::LEN):           return OpCode::LEN;
        default: return std::nullopt;
    }
}

std::string_view opcode_name(OpCode op) noexcept {
    switch (op) {
        case OpCode::CONST:         return "CONST";
        case OpCode::ADD:           return "ADD";
        case OpCode::SUB:           return "SUB";
        case OpCode::MUL:           return "MUL";
        case OpCode::DIV:           return "DIV";
        case OpCode::MOD:           return "MOD";
        case OpCode::NEG:           return "NEG";
        case OpCode::POP:           return "POP";
        case OpCode::PRINT:         return "PRINT";
        case OpCode::HALT:          return "HALT";
        case OpCode::LOAD_LOCAL:    return "LOAD_LOCAL";
        case OpCode::STORE_LOCAL:   return "STORE_LOCAL";
        case OpCode::EQ:            return "EQ";
        case OpCode::NE:            return "NE";
        case OpCode::LT:            return "LT";
        case OpCode::LE:            return "LE";
        case OpCode::GT:            return "GT";
        case OpCode::GE:            return "GE";
        case OpCode::NOT:           return "NOT";
        case OpCode::JUMP:          return "JUMP";
        case OpCode::JUMP_IF_FALSE: return "JUMP_IF_FALSE";
        case OpCode::CALL:          return "CALL";
        case OpCode::RET_VALUE:     return "RET_VALUE";
        case OpCode::RET_VOID:      return "RET_VOID";
        case OpCode::CONCAT:        return "CONCAT";
        case OpCode::NEW_ARRAY:     return "NEW_ARRAY";
        case OpCode::ARRAY_GET:     return "ARRAY_GET";
        case OpCode::ARRAY_SET:     return "ARRAY_SET";
        case OpCode::ARRAY_PUSH:    return "ARRAY_PUSH";
        case OpCode::ARRAY_POP:     return "ARRAY_POP";
        case OpCode::LEN:           return "LEN";
    }
    return "<UNKNOWN>";
}

std::size_t operand_byte_width(OpCode op) noexcept {
    switch (op) {
        case OpCode::CONST:
        case OpCode::LOAD_LOCAL:
        case OpCode::STORE_LOCAL:
        case OpCode::CALL:
        case OpCode::NEW_ARRAY:
            return 2; // little-endian uint16_t
        case OpCode::JUMP:
        case OpCode::JUMP_IF_FALSE:
            return 4; // little-endian uint32_t absolute byte offset
        case OpCode::ADD:
        case OpCode::SUB:
        case OpCode::MUL:
        case OpCode::DIV:
        case OpCode::MOD:
        case OpCode::NEG:
        case OpCode::POP:
        case OpCode::PRINT:
        case OpCode::HALT:
        case OpCode::EQ:
        case OpCode::NE:
        case OpCode::LT:
        case OpCode::LE:
        case OpCode::GT:
        case OpCode::GE:
        case OpCode::NOT:
        case OpCode::RET_VALUE:
        case OpCode::RET_VOID:
        case OpCode::CONCAT:
        case OpCode::ARRAY_GET:
        case OpCode::ARRAY_SET:
        case OpCode::ARRAY_PUSH:
        case OpCode::ARRAY_POP:
        case OpCode::LEN:
            return 0;
    }
    return 0;
}

} // namespace tavs

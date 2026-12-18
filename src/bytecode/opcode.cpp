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
        case static_cast<std::uint8_t>(OpCode::DEC_ADD):       return OpCode::DEC_ADD;
        case static_cast<std::uint8_t>(OpCode::DEC_SUB):       return OpCode::DEC_SUB;
        case static_cast<std::uint8_t>(OpCode::DEC_MUL):       return OpCode::DEC_MUL;
        case static_cast<std::uint8_t>(OpCode::DEC_DIV):       return OpCode::DEC_DIV;
        case static_cast<std::uint8_t>(OpCode::DEC_NEG):       return OpCode::DEC_NEG;
        case static_cast<std::uint8_t>(OpCode::DEC_ABS):       return OpCode::DEC_ABS;
        case static_cast<std::uint8_t>(OpCode::DEC_ROUND):     return OpCode::DEC_ROUND;
        case static_cast<std::uint8_t>(OpCode::DEC_LT):        return OpCode::DEC_LT;
        case static_cast<std::uint8_t>(OpCode::DEC_LE):        return OpCode::DEC_LE;
        case static_cast<std::uint8_t>(OpCode::DEC_GT):        return OpCode::DEC_GT;
        case static_cast<std::uint8_t>(OpCode::DEC_GE):        return OpCode::DEC_GE;
        case static_cast<std::uint8_t>(OpCode::INT_TO_DEC):    return OpCode::INT_TO_DEC;
        case static_cast<std::uint8_t>(OpCode::F64_ADD):       return OpCode::F64_ADD;
        case static_cast<std::uint8_t>(OpCode::F64_SUB):       return OpCode::F64_SUB;
        case static_cast<std::uint8_t>(OpCode::F64_MUL):       return OpCode::F64_MUL;
        case static_cast<std::uint8_t>(OpCode::F64_DIV):       return OpCode::F64_DIV;
        case static_cast<std::uint8_t>(OpCode::F64_NEG):       return OpCode::F64_NEG;
        case static_cast<std::uint8_t>(OpCode::F64_SQRT):      return OpCode::F64_SQRT;
        case static_cast<std::uint8_t>(OpCode::F64_LT):        return OpCode::F64_LT;
        case static_cast<std::uint8_t>(OpCode::F64_LE):        return OpCode::F64_LE;
        case static_cast<std::uint8_t>(OpCode::F64_GT):        return OpCode::F64_GT;
        case static_cast<std::uint8_t>(OpCode::F64_GE):        return OpCode::F64_GE;
        case static_cast<std::uint8_t>(OpCode::INT_TO_F64):    return OpCode::INT_TO_F64;
        case static_cast<std::uint8_t>(OpCode::F64_TO_INT):    return OpCode::F64_TO_INT;
        case static_cast<std::uint8_t>(OpCode::DEC_TO_F64):    return OpCode::DEC_TO_F64;
        case static_cast<std::uint8_t>(OpCode::F64_TO_DEC):    return OpCode::F64_TO_DEC;
        case static_cast<std::uint8_t>(OpCode::VIEW_GET):      return OpCode::VIEW_GET;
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
        case OpCode::DEC_ADD:       return "DEC_ADD";
        case OpCode::DEC_SUB:       return "DEC_SUB";
        case OpCode::DEC_MUL:       return "DEC_MUL";
        case OpCode::DEC_DIV:       return "DEC_DIV";
        case OpCode::DEC_NEG:       return "DEC_NEG";
        case OpCode::DEC_ABS:       return "DEC_ABS";
        case OpCode::DEC_ROUND:     return "DEC_ROUND";
        case OpCode::DEC_LT:        return "DEC_LT";
        case OpCode::DEC_LE:        return "DEC_LE";
        case OpCode::DEC_GT:        return "DEC_GT";
        case OpCode::DEC_GE:        return "DEC_GE";
        case OpCode::INT_TO_DEC:    return "INT_TO_DEC";
        case OpCode::F64_ADD:       return "F64_ADD";
        case OpCode::F64_SUB:       return "F64_SUB";
        case OpCode::F64_MUL:       return "F64_MUL";
        case OpCode::F64_DIV:       return "F64_DIV";
        case OpCode::F64_NEG:       return "F64_NEG";
        case OpCode::F64_SQRT:      return "F64_SQRT";
        case OpCode::F64_LT:        return "F64_LT";
        case OpCode::F64_LE:        return "F64_LE";
        case OpCode::F64_GT:        return "F64_GT";
        case OpCode::F64_GE:        return "F64_GE";
        case OpCode::INT_TO_F64:    return "INT_TO_F64";
        case OpCode::F64_TO_INT:    return "F64_TO_INT";
        case OpCode::DEC_TO_F64:    return "DEC_TO_F64";
        case OpCode::F64_TO_DEC:    return "F64_TO_DEC";
        case OpCode::VIEW_GET:      return "VIEW_GET";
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
            return 2;
        case OpCode::JUMP:
        case OpCode::JUMP_IF_FALSE:
            return 4;
        default:
            return 0;
    }
}

} // namespace tavs

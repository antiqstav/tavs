#include "bytecode/disassembler.hpp"
#include "bytecode/opcode.hpp"

#include <iomanip>
#include <sstream>

namespace tavs {

namespace {

std::string format_offset(std::size_t offset) {
    std::ostringstream out;
    out << std::setw(4) << std::setfill('0') << offset;
    return out.str();
}

} // namespace

std::string disassemble_instruction(const Chunk& chunk,
                                    std::size_t offset,
                                    std::size_t& next_offset,
                                    const Module* module) {
    const auto& code = chunk.code();
    std::ostringstream out;
    out << format_offset(offset) << "  ";

    if (offset >= code.size()) {
        out << "<OUT OF BOUNDS>";
        next_offset = code.size();
        return out.str();
    }

    const std::uint8_t raw_op = code[offset];
    const auto op = decode_opcode(raw_op);
    if (!op.has_value()) {
        out << "<UNKNOWN 0x"
            << std::hex << std::uppercase << std::setw(2) << std::setfill('0')
            << static_cast<unsigned>(raw_op) << '>';
        next_offset = offset + 1;
        return out.str();
    }

    if (*op == OpCode::CONST) {
        const auto const_index = chunk.read_u16(offset + 1);
        if (!const_index.has_value()) {
            out << std::left << std::setw(12) << opcode_name(*op) << " <TRUNCATED>";
            next_offset = code.size();
            return out.str();
        }

        out << std::left << std::setw(12) << opcode_name(*op) << ' ' << *const_index;
        if (*const_index < chunk.constants().size()) {
            out << "  ; " << format_constant(chunk.constants()[*const_index]);
        } else {
            out << "  ; <INVALID CONSTANT>";
        }
        next_offset = offset + 1 + operand_byte_width(*op);
        return out.str();
    }

    if (*op == OpCode::LOAD_LOCAL || *op == OpCode::STORE_LOCAL) {
        const auto slot = chunk.read_u16(offset + 1);
        if (!slot.has_value()) {
            out << std::left << std::setw(14) << opcode_name(*op) << " <TRUNCATED>";
            next_offset = code.size();
            return out.str();
        }

        out << std::left << std::setw(14) << opcode_name(*op) << ' ' << *slot;
        if (*slot >= chunk.local_count()) {
            out << "  ; <INVALID LOCAL>";
        }
        next_offset = offset + 1 + operand_byte_width(*op);
        return out.str();
    }

    if (*op == OpCode::CALL) {
        const auto func_index = chunk.read_u16(offset + 1);
        if (!func_index.has_value()) {
            out << std::left << std::setw(14) << opcode_name(*op) << " <TRUNCATED>";
            next_offset = code.size();
            return out.str();
        }

        out << std::left << std::setw(14) << opcode_name(*op) << ' ' << *func_index;
        if (module != nullptr) {
            if (*func_index < module->functions.size()) {
                out << "  ; " << module->functions[*func_index].name;
            } else {
                out << "  ; <INVALID FUNCTION>";
            }
        }
        next_offset = offset + 1 + operand_byte_width(*op);
        return out.str();
    }

    if (*op == OpCode::NEW_ARRAY) {
        const auto count = chunk.read_u16(offset + 1);
        if (!count.has_value()) {
            out << std::left << std::setw(14) << opcode_name(*op) << " <TRUNCATED>";
            next_offset = code.size();
            return out.str();
        }
        out << std::left << std::setw(14) << opcode_name(*op) << ' ' << *count;
        next_offset = offset + 1 + operand_byte_width(*op);
        return out.str();
    }

    if (*op == OpCode::JUMP || *op == OpCode::JUMP_IF_FALSE) {
        const auto target = chunk.read_u32(offset + 1);
        if (!target.has_value()) {
            out << std::left << std::setw(14) << opcode_name(*op) << " <TRUNCATED>";
            next_offset = code.size();
            return out.str();
        }

        out << std::left << std::setw(14) << opcode_name(*op) << ' ' << format_offset(*target);
        if (*target >= code.size()) {
            out << "  ; <INVALID TARGET>";
        }
        next_offset = offset + 1 + operand_byte_width(*op);
        return out.str();
    }

    out << opcode_name(*op);
    next_offset = offset + 1 + operand_byte_width(*op);
    return out.str();
}

std::string disassemble(const Chunk& chunk, std::string_view title, const Module* module) {
    std::ostringstream out;
    if (!title.empty()) {
        out << "== " << title << " ==\n";
    }

    std::size_t offset = 0;
    while (offset < chunk.code().size()) {
        std::size_t next_offset = offset;
        out << disassemble_instruction(chunk, offset, next_offset, module) << '\n';
        if (next_offset <= offset) {
            break;
        }
        offset = next_offset;
    }

    return out.str();
}

std::string disassemble(const Module& module) {
    std::ostringstream out;
    for (std::size_t i = 0; i < module.functions.size(); ++i) {
        const Function& fn = module.functions[i];
        if (i > 0) {
            out << '\n';
        }
        std::ostringstream header;
        header << "fn[" << i << "] " << (fn.name.empty() ? "<anonymous>" : fn.name) << '(';
        for (std::size_t p = 0; p < fn.param_types.size(); ++p) {
            if (p > 0) {
                header << ", ";
            }
            header << type_name(fn.param_types[p]);
        }
        header << ") -> " << type_name(fn.return_type)
               << " [locals: " << fn.chunk.local_count() << ']';
        if (fn.is_exported) {
            header << " [export]";
        }
        if (fn.is_noalloc) {
            header << " [@noalloc]";
        }
        if (i == module.entry_function) {
            header << " [entry]";
        }
        out << disassemble(fn.chunk, header.str(), &module);
    }
    return out.str();
}

} // namespace tavs

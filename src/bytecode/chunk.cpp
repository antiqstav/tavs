#include "bytecode/chunk.hpp"

#include <algorithm>
#include <limits>

namespace tavs {

std::optional<std::uint16_t> Chunk::add_constant(Constant constant) {
    if (constants_.size() >= kMaxConstants) {
        return std::nullopt;
    }
    const auto index = static_cast<std::uint16_t>(constants_.size());
    constants_.push_back(std::move(constant));
    return index;
}

std::optional<std::uint16_t> Chunk::add_constant(Value value) {
    if (value.is_int()) {
        return add_constant(Constant::from_int(value.as_int()));
    }
    if (value.is_bool()) {
        return add_constant(Constant::from_bool(value.as_bool()));
    }
    if (value.is_dec()) {
        return add_constant(Constant::from_dec(value.as_dec_raw()));
    }
    if (value.is_f64()) {
        return add_constant(Constant::from_f64(value.as_f64()));
    }
    return std::nullopt;
}

void Chunk::emit_op(OpCode op, std::optional<SourceSpan> span) {
    if (span.has_value()) {
        spans_.push_back(BytecodeSpanEntry{code_.size(), *span});
    }
    code_.push_back(static_cast<std::uint8_t>(op));
}

void Chunk::emit_u16(std::uint16_t value) {
    code_.push_back(static_cast<std::uint8_t>(value & 0xFFu));
    code_.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xFFu));
}

void Chunk::emit_u32(std::uint32_t value) {
    code_.push_back(static_cast<std::uint8_t>(value & 0xFFu));
    code_.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xFFu));
    code_.push_back(static_cast<std::uint8_t>((value >> 16u) & 0xFFu));
    code_.push_back(static_cast<std::uint8_t>((value >> 24u) & 0xFFu));
}

void Chunk::emit_const(std::uint16_t constant_index, std::optional<SourceSpan> span) {
    emit_op(OpCode::CONST, span);
    emit_u16(constant_index);
}

void Chunk::emit_load_local(std::uint16_t slot, std::optional<SourceSpan> span) {
    emit_op(OpCode::LOAD_LOCAL, span);
    emit_u16(slot);
}

void Chunk::emit_store_local(std::uint16_t slot, std::optional<SourceSpan> span) {
    emit_op(OpCode::STORE_LOCAL, span);
    emit_u16(slot);
}

void Chunk::emit_call(std::uint16_t function_index, std::optional<SourceSpan> span) {
    emit_op(OpCode::CALL, span);
    emit_u16(function_index);
}

void Chunk::emit_new_array(std::uint16_t count, std::optional<SourceSpan> span) {
    emit_op(OpCode::NEW_ARRAY, span);
    emit_u16(count);
}

std::size_t Chunk::emit_jump(OpCode jump_op, std::optional<SourceSpan> span) {
    emit_op(jump_op, span);
    const std::size_t operand_offset = code_.size();
    emit_u32(0);
    return operand_offset;
}

bool Chunk::patch_jump(std::size_t operand_offset, std::size_t target_offset) noexcept {
    if (operand_offset > code_.size() || code_.size() - operand_offset < 4) {
        return false;
    }
    if (target_offset > std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }
    const auto target = static_cast<std::uint32_t>(target_offset);
    code_[operand_offset + 0] = static_cast<std::uint8_t>(target & 0xFFu);
    code_[operand_offset + 1] = static_cast<std::uint8_t>((target >> 8u) & 0xFFu);
    code_[operand_offset + 2] = static_cast<std::uint8_t>((target >> 16u) & 0xFFu);
    code_[operand_offset + 3] = static_cast<std::uint8_t>((target >> 24u) & 0xFFu);
    return true;
}

bool Chunk::emit_jump_to(OpCode jump_op,
                         std::size_t target_offset,
                         std::optional<SourceSpan> span) {
    if (target_offset > std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }
    emit_op(jump_op, span);
    emit_u32(static_cast<std::uint32_t>(target_offset));
    return true;
}

void Chunk::emit_raw_byte(std::uint8_t byte) {
    code_.push_back(byte);
}

std::optional<std::uint16_t> Chunk::read_u16(std::size_t offset) const noexcept {
    if (offset > code_.size() || code_.size() - offset < 2) {
        return std::nullopt;
    }
    const auto lo = static_cast<std::uint16_t>(code_[offset]);
    const auto hi = static_cast<std::uint16_t>(code_[offset + 1]);
    return static_cast<std::uint16_t>(lo | static_cast<std::uint16_t>(hi << 8u));
}

std::optional<std::uint32_t> Chunk::read_u32(std::size_t offset) const noexcept {
    if (offset > code_.size() || code_.size() - offset < 4) {
        return std::nullopt;
    }
    const auto b0 = static_cast<std::uint32_t>(code_[offset + 0]);
    const auto b1 = static_cast<std::uint32_t>(code_[offset + 1]);
    const auto b2 = static_cast<std::uint32_t>(code_[offset + 2]);
    const auto b3 = static_cast<std::uint32_t>(code_[offset + 3]);
    return b0 | (b1 << 8u) | (b2 << 16u) | (b3 << 24u);
}

std::optional<SourceSpan> Chunk::lookup_span(std::size_t offset) const noexcept {
    const auto it = std::lower_bound(
        spans_.begin(),
        spans_.end(),
        offset,
        [](const BytecodeSpanEntry& entry, std::size_t target) {
            return entry.offset < target;
        });
    if (it != spans_.end() && it->offset == offset) {
        return it->span;
    }
    return std::nullopt;
}

} // namespace tavs

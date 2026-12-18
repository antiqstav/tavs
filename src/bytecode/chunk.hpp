#pragma once

#include "bytecode/constant.hpp"
#include "bytecode/opcode.hpp"
#include "common/source.hpp"
#include "vm/value.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace tavs {

struct BytecodeSpanEntry {
    std::size_t offset = 0;
    SourceSpan span{};
};

// Contiguous instruction bytes plus a constant table indexed by uint16_t,
// local-slot metadata, and optional instruction-offset-to-source-span mappings.
class Chunk {
public:
    static constexpr std::size_t kMaxConstants = 65536;
    static constexpr std::size_t kMaxLocals = 65536;

    // Adds a literal to the constant table. Returns std::nullopt if full.
    [[nodiscard]] std::optional<std::uint16_t> add_constant(Constant constant);

    // Backwards-compatible overload for scalar int/bool Value constants in tests.
    [[nodiscard]] std::optional<std::uint16_t> add_constant(Value value);

    void set_local_count(std::size_t count) noexcept { local_count_ = count; }
    [[nodiscard]] std::size_t local_count() const noexcept { return local_count_; }

    void emit_op(OpCode op, std::optional<SourceSpan> span = std::nullopt);
    void emit_u16(std::uint16_t value);
    void emit_u32(std::uint32_t value);
    void emit_const(std::uint16_t constant_index, std::optional<SourceSpan> span = std::nullopt);
    void emit_load_local(std::uint16_t slot, std::optional<SourceSpan> span = std::nullopt);
    void emit_store_local(std::uint16_t slot, std::optional<SourceSpan> span = std::nullopt);
    void emit_call(std::uint16_t function_index, std::optional<SourceSpan> span = std::nullopt);
    void emit_new_array(std::uint16_t count, std::optional<SourceSpan> span = std::nullopt);

    // Emits a jump instruction with a placeholder 4-byte target and returns the
    // byte offset of the 4-byte target operand to pass to patch_jump().
    [[nodiscard]] std::size_t emit_jump(OpCode jump_op,
                                        std::optional<SourceSpan> span = std::nullopt);
    [[nodiscard]] bool patch_jump(std::size_t operand_offset, std::size_t target_offset) noexcept;
    [[nodiscard]] bool emit_jump_to(OpCode jump_op,
                                    std::size_t target_offset,
                                    std::optional<SourceSpan> span = std::nullopt);

    void emit_raw_byte(std::uint8_t byte);

    // Direct setters for binary deserialization and bytecode optimization passes.
    void set_code(std::vector<std::uint8_t> bytes) noexcept { code_ = std::move(bytes); }
    void set_constants(std::vector<Constant> constants) noexcept { constants_ = std::move(constants); }
    void set_spans(std::vector<BytecodeSpanEntry> spans) noexcept { spans_ = std::move(spans); }

    // Checked little-endian readers at byte offset.
    [[nodiscard]] std::optional<std::uint16_t> read_u16(std::size_t offset) const noexcept;
    [[nodiscard]] std::optional<std::uint32_t> read_u32(std::size_t offset) const noexcept;

    // Looks up the recorded source span for an instruction starting at `offset`.
    [[nodiscard]] std::optional<SourceSpan> lookup_span(std::size_t offset) const noexcept;

    [[nodiscard]] const std::vector<std::uint8_t>& code() const noexcept { return code_; }
    [[nodiscard]] const std::vector<Constant>& constants() const noexcept { return constants_; }
    [[nodiscard]] const std::vector<BytecodeSpanEntry>& spans() const noexcept { return spans_; }

private:
    std::vector<std::uint8_t> code_;
    std::vector<Constant> constants_;
    std::vector<BytecodeSpanEntry> spans_;
    std::size_t local_count_ = 0;
};

} // namespace tavs

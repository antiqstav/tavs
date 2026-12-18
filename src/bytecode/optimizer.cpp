#include "bytecode/optimizer.hpp"

#include "bytecode/opcode.hpp"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace tavs {

namespace {

struct DecodedInst {
    std::size_t old_offset = 0;
    std::size_t old_next = 0;
    OpCode op = OpCode::HALT;
    std::uint16_t u16_operand = 0;
    std::uint32_t u32_operand = 0;
    std::optional<SourceSpan> span;
    bool keep = true;
};

void optimize_chunk(Chunk& chunk, OptimizeStats& stats) {
    const auto& code = chunk.code();
    if (code.empty()) {
        return;
    }

    // 1. Decode all instructions cleanly.
    std::vector<DecodedInst> insts;
    std::size_t off = 0;
    while (off < code.size()) {
        const auto op = decode_opcode(code[off]);
        if (!op.has_value()) {
            return; // Bail out safely on malformed bytecode.
        }
        const std::size_t width = operand_byte_width(*op);
        if (code.size() - off < 1 + width) {
            return;
        }

        DecodedInst di;
        di.old_offset = off;
        di.old_next = off + 1 + width;
        di.op = *op;
        di.span = chunk.lookup_span(off);
        if (width == 2) {
            di.u16_operand = *chunk.read_u16(off + 1);
        } else if (width == 4) {
            di.u32_operand = *chunk.read_u32(off + 1);
        }
        insts.push_back(di);
        off = di.old_next;
    }

    // 2. Mark redundant `JUMP next_pc` instructions for removal.
    bool changed = false;
    for (auto& di : insts) {
        if (di.op == OpCode::JUMP && di.u32_operand == di.old_next) {
            di.keep = false;
            ++stats.redundant_jumps_removed;
            changed = true;
        }
    }

    // 3. Deduplicate constant pool entries (always safe; preserves all semantics).
    std::vector<Constant> deduped_constants;
    std::vector<std::uint16_t> const_remap(chunk.constants().size(), 0);
    for (std::size_t i = 0; i < chunk.constants().size(); ++i) {
        const Constant& c = chunk.constants()[i];
        std::optional<std::uint16_t> existing;
        for (std::size_t j = 0; j < deduped_constants.size(); ++j) {
            if (deduped_constants[j] == c) {
                existing = static_cast<std::uint16_t>(j);
                break;
            }
        }
        if (existing.has_value()) {
            const_remap[i] = *existing;
            ++stats.constants_deduplicated;
            changed = true;
        } else {
            const_remap[i] = static_cast<std::uint16_t>(deduped_constants.size());
            deduped_constants.push_back(c);
        }
    }

    if (!changed) {
        return;
    }

    // 4. Compute old_offset -> new_offset mapping (removed JUMPs map to next kept offset).
    std::unordered_map<std::size_t, std::size_t> offset_map;
    std::size_t new_cursor = 0;
    for (const auto& di : insts) {
        offset_map[di.old_offset] = new_cursor;
        if (di.keep) {
            new_cursor += 1 + operand_byte_width(di.op);
        }
    }
    offset_map[code.size()] = new_cursor;

    // 5. Re-emit optimized instructions with patched jump targets and spans.
    Chunk rebuilt;
    rebuilt.set_local_count(chunk.local_count());
    rebuilt.set_constants(std::move(deduped_constants));

    for (const auto& di : insts) {
        if (!di.keep) {
            continue;
        }
        const std::size_t width = operand_byte_width(di.op);
        if (di.op == OpCode::CONST) {
            const std::uint16_t mapped =
                (di.u16_operand < const_remap.size()) ? const_remap[di.u16_operand] : di.u16_operand;
            rebuilt.emit_const(mapped, di.span);
        } else if (width == 2) {
            rebuilt.emit_op(di.op, di.span);
            rebuilt.emit_u16(di.u16_operand);
        } else if (width == 4) {
            const auto it = offset_map.find(di.u32_operand);
            const std::size_t new_target = (it != offset_map.end()) ? it->second : di.u32_operand;
            (void)rebuilt.emit_jump_to(di.op, new_target, di.span);
        } else {
            rebuilt.emit_op(di.op, di.span);
        }
    }

    chunk = std::move(rebuilt);
}

} // namespace

OptimizeStats optimize_module(Module& module) {
    OptimizeStats stats;
    for (Function& fn : module.functions) {
        optimize_chunk(fn.chunk, stats);
    }
    return stats;
}

} // namespace tavs

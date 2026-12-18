#pragma once

#include "bytecode/chunk.hpp"
#include "bytecode/module.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace tavs {

// Formats a single instruction at `offset` and writes the byte offset of the
// next instruction to `next_offset`. Safely handles unknown opcodes,
// truncated operands, and invalid constant/local/function indices.
[[nodiscard]] std::string disassemble_instruction(const Chunk& chunk,
                                                  std::size_t offset,
                                                  std::size_t& next_offset,
                                                  const Module* module = nullptr);

// Disassembles every instruction in a single chunk into human-readable lines.
[[nodiscard]] std::string disassemble(const Chunk& chunk,
                                      std::string_view title = "",
                                      const Module* module = nullptr);

// Disassembles every function in a compiled module with signatures and local counts.
[[nodiscard]] std::string disassemble(const Module& module);

} // namespace tavs

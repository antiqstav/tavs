#pragma once

#include "bytecode/module.hpp"

#include <cstddef>

namespace tavs {

struct OptimizeStats {
    std::size_t redundant_jumps_removed = 0;
    std::size_t constants_deduplicated = 0;
};

// Runs safe bytecode-level peephole optimizations over a compiled Module:
//   1. Removes unconditional JUMPs targeting the immediately following instruction
//      (while updating all jump targets and source-span byte offsets).
//   2. Deduplicates identical constants within each function's constant table.
// Preserves evaluation order, runtime error semantics, and CFG verifiability.
OptimizeStats optimize_module(Module& module);

} // namespace tavs

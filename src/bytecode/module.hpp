#pragma once

#include "bytecode/chunk.hpp"
#include "frontend/types.hpp"
#include "vm/decimal_math.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace tavs {

// Compiled function metadata and bytecode chunk.
struct Function {
    std::string name;
    std::vector<Type> param_types;
    Type return_type = Type::Unit();
    // All local slot types in order: parameter slots [0..param_types.size()-1],
    // followed by locally declared variables.
    std::vector<Type> local_types;
    bool is_exported = false;
    bool is_noalloc = false;
    Chunk chunk;
};

// Reproducibility and version metadata stored with compiled modules.
struct ModuleMetadata {
    std::string compiler_version = "3.0.0";
    std::uint32_t dec_scale = static_cast<std::uint32_t>(kDecScale);
    RoundingMode rounding_mode = RoundingMode::HalfEven;
    std::vector<std::string> dependencies; // Imported logical module paths
};

// Self-contained executable bytecode module.
struct Module {
    static constexpr std::size_t kMaxFunctions = 65536;

    std::string source_name;
    std::uint16_t entry_function = 0;
    ModuleMetadata metadata;
    std::vector<Function> functions;
};

} // namespace tavs

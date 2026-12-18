#pragma once

#include "bytecode/chunk.hpp"
#include "frontend/types.hpp"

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
    Chunk chunk;
};

// Self-contained executable bytecode module.
struct Module {
    static constexpr std::size_t kMaxFunctions = 65536;

    std::string source_name;
    std::uint16_t entry_function = 0;
    std::vector<Function> functions;
};

} // namespace tavs

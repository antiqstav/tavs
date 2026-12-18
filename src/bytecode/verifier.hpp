#pragma once

#include "bytecode/module.hpp"
#include "common/diagnostic.hpp"

#include <cstddef>

namespace tavs {

namespace verify {
inline constexpr std::size_t kMaxVerifyStackHeight = 4096;
} // namespace verify

// Verifies structural validity (all bytes including unreachable code) and
// reachable control-flow type/stack/local-initialization invariants (fixed-point CFG).
[[nodiscard]] Status verify_module(const Module& module);

} // namespace tavs

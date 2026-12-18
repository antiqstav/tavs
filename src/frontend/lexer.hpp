#pragma once

#include "common/diagnostic.hpp"
#include "common/source.hpp"
#include "frontend/token.hpp"

#include <optional>
#include <vector>

namespace tavs {

struct LexResult {
    std::vector<Token> tokens;
    std::optional<Diagnostic> error;
    std::vector<Diagnostic> errors;

    [[nodiscard]] bool ok() const noexcept { return errors.empty() && !error.has_value(); }
};

// Tokenizes ASCII Tavs source text into tokens with byte-offset spans.
// Continues scanning after lexical errors to report multiple errors cleanly.
[[nodiscard]] LexResult lex(const SourceFile& source);

} // namespace tavs

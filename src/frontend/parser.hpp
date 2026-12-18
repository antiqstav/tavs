#pragma once

#include "common/diagnostic.hpp"
#include "frontend/ast.hpp"
#include "frontend/token.hpp"

#include <cstddef>
#include <optional>
#include <vector>

namespace tavs {

struct ParserOptions {
    std::size_t max_nesting_depth = 128;
    std::size_t max_errors = 20;
};

struct ParseResult {
    Program program;
    std::optional<Diagnostic> error;
    std::vector<Diagnostic> errors;

    [[nodiscard]] bool ok() const noexcept { return errors.empty() && !error.has_value(); }
};

// Parses a token stream (ending in TokenKind::Eof) into an explicit AST
// using precedence-based recursive descent with statement-level error recovery.
[[nodiscard]] ParseResult parse(const std::vector<Token>& tokens,
                                ParserOptions options = {});

} // namespace tavs

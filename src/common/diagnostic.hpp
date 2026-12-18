#pragma once

#include "common/source.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace tavs {

enum class ErrorCategory {
    Lexical,
    Parse,
    NameResolution,
    Type,
    BytecodeValidation,
    Runtime,
};

struct StackFrameTrace {
    std::string function_name;
    std::size_t bytecode_offset = 0;
    std::optional<SourceSpan> span;
};

struct Diagnostic {
    ErrorCategory category = ErrorCategory::Runtime;
    std::string message;
    std::optional<std::size_t> bytecode_offset;
    std::optional<SourceSpan> span;
    std::vector<StackFrameTrace> stack_trace;
};

struct Status {
    std::optional<Diagnostic> error;

    [[nodiscard]] bool ok() const noexcept { return !error.has_value(); }

    static Status success() { return Status{std::nullopt}; }

    static Status fail(ErrorCategory category,
                       std::string message,
                       std::optional<std::size_t> bytecode_offset = std::nullopt,
                       std::optional<SourceSpan> span = std::nullopt,
                       std::vector<StackFrameTrace> stack_trace = {}) {
        return Status{Diagnostic{
            category,
            std::move(message),
            bytecode_offset,
            span,
            std::move(stack_trace),
        }};
    }
};

[[nodiscard]] std::string to_string(ErrorCategory category);
[[nodiscard]] std::string format_diagnostic(const Diagnostic& diag);
[[nodiscard]] std::string format_diagnostic(const Diagnostic& diag, const SourceFile& source);

} // namespace tavs

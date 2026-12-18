#include "common/diagnostic.hpp"

#include <algorithm>
#include <sstream>

namespace tavs {

namespace {

void append_stack_trace(std::ostringstream& out,
                        const std::vector<StackFrameTrace>& trace,
                        const SourceFile* source) {
    if (trace.empty()) {
        return;
    }
    out << "\nstack trace:";
    for (const auto& frame : trace) {
        out << "\n  at " << frame.function_name << " (";
        if (source != nullptr && frame.span.has_value()) {
            const SourceLocation loc = source->location_of(frame.span->offset);
            out << source->name() << ':' << loc.line << ':' << loc.column;
        } else {
            out << "offset " << frame.bytecode_offset;
        }
        out << ')';
    }
}

} // namespace

std::string to_string(ErrorCategory category) {
    switch (category) {
        case ErrorCategory::Lexical:
            return "lexical error";
        case ErrorCategory::Parse:
            return "parse error";
        case ErrorCategory::NameResolution:
            return "name error";
        case ErrorCategory::Type:
            return "type error";
        case ErrorCategory::BytecodeValidation:
            return "bytecode validation error";
        case ErrorCategory::Runtime:
            return "runtime error";
    }
    return "unknown error";
}

std::string format_diagnostic(const Diagnostic& diag) {
    std::ostringstream out;
    out << to_string(diag.category);
    if (diag.bytecode_offset.has_value()) {
        out << " at offset " << *diag.bytecode_offset;
    }
    out << ": " << diag.message;
    append_stack_trace(out, diag.stack_trace, nullptr);
    return out.str();
}

std::string format_diagnostic(const Diagnostic& diag, const SourceFile& source) {
    if (!diag.span.has_value()) {
        std::ostringstream out;
        out << to_string(diag.category);
        if (diag.bytecode_offset.has_value()) {
            out << " at offset " << *diag.bytecode_offset;
        }
        out << ": " << diag.message;
        append_stack_trace(out, diag.stack_trace, &source);
        return out.str();
    }

    const SourceSpan span = *diag.span;
    const SourceLocation loc = source.location_of(span.offset);
    const std::string_view line = source.line_text(loc.line);

    std::ostringstream out;
    out << source.name() << ':' << loc.line << ':' << loc.column << ": "
        << to_string(diag.category) << ": " << diag.message << '\n';
    out << "    " << line << '\n';

    const std::size_t col_zero_based = loc.column > 0 ? loc.column - 1 : 0;
    const std::size_t remaining = (col_zero_based < line.size()) ? (line.size() - col_zero_based) : 1;
    const std::size_t caret_count = std::max<std::size_t>(1, std::min(span.length, remaining));

    out << "    ";
    for (std::size_t i = 0; i < col_zero_based; ++i) {
        out << (i < line.size() && line[i] == '\t' ? '\t' : ' ');
    }
    for (std::size_t i = 0; i < caret_count; ++i) {
        out << '^';
    }
    append_stack_trace(out, diag.stack_trace, &source);
    return out.str();
}

} // namespace tavs

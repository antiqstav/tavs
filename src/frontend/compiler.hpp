#pragma once

#include "bytecode/module.hpp"
#include "common/diagnostic.hpp"
#include "common/source.hpp"
#include "frontend/ast.hpp"
#include "frontend/checker.hpp"
#include "frontend/parser.hpp"

#include <optional>
#include <string_view>
#include <vector>

namespace tavs {

struct CompileOptions {
    ParserOptions parser{};
    bool optimize = true;
};

struct CompileResult {
    std::optional<Module> module;
    std::optional<Diagnostic> error;
    std::vector<Diagnostic> errors;

    [[nodiscard]] bool ok() const noexcept {
        return module.has_value() && errors.empty() && !error.has_value();
    }
};

// Compiles a name-resolved and type-checked AST into an executable bytecode Module.
[[nodiscard]] CompileResult compile_ast(const Program& program,
                                        const CheckedProgram& checked,
                                        std::string_view source_name = "",
                                        bool optimize = true);

// Runs lex -> parse -> static name/type checks without emitting bytecode or running the VM.
[[nodiscard]] CheckResult check_source(const SourceFile& source, ParserOptions options = {});

// Full frontend pipeline: SourceFile -> Lexer -> Parser -> Checker -> Compiler -> (Optimizer) -> Module.
[[nodiscard]] CompileResult compile_source(const SourceFile& source,
                                           CompileOptions options = {});

// Convenience overload preserving existing M2-M7 ParserOptions call sites.
[[nodiscard]] CompileResult compile_source(const SourceFile& source, ParserOptions parser_options);

} // namespace tavs

#pragma once

#include "bytecode/module.hpp"
#include "common/diagnostic.hpp"
#include "common/source.hpp"
#include "frontend/ast.hpp"
#include "frontend/checker.hpp"
#include "frontend/parser.hpp"

#include <optional>
#include <string>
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
                                        bool optimize = true,
                                        std::vector<std::string> dependencies = {});

// Runs lex -> parse -> static name/type checks without emitting bytecode or running the VM.
[[nodiscard]] CheckResult check_source(const SourceFile& source, ParserOptions options = {});

// Full frontend pipeline for a single in-memory SourceFile.
[[nodiscard]] CompileResult compile_source(const SourceFile& source,
                                           CompileOptions options = {});

[[nodiscard]] CompileResult compile_source(const SourceFile& source, ParserOptions parser_options);

// Compiles a .tavs file from disk, recursively resolving `import "rel.tavs";` declarations
// with cycle detection and dependency recording in ModuleMetadata.
[[nodiscard]] CompileResult compile_file(const std::string& file_path,
                                         CompileOptions options = {});

} // namespace tavs

#pragma once

#include "common/diagnostic.hpp"
#include "frontend/ast.hpp"
#include "frontend/types.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace tavs {

enum class BuiltinKind : std::uint8_t {
    None,
    Len,
    Push,
    Pop,
};

struct FunctionCheckInfo {
    std::uint16_t index = 0;
    std::string name;
    std::vector<Type> param_types;
    Type return_type = Type::Unit();
    // Parameter slot types followed by body local variable slot types.
    std::vector<Type> local_types;
};

// Verified name-resolution and static-type information attached to an AST Program.
class CheckedProgram {
public:
    // Entry function is always functions()[0]; user functions occupy [1..N].
    [[nodiscard]] const std::vector<FunctionCheckInfo>& functions() const noexcept {
        return functions_;
    }

    // Convenience accessors for the synthetic top-level entry function (index 0).
    [[nodiscard]] std::size_t local_count() const noexcept {
        return functions_.empty() ? 0 : functions_[0].local_types.size();
    }
    [[nodiscard]] const std::vector<Type>& local_types() const noexcept {
        return functions_[0].local_types;
    }

    [[nodiscard]] std::optional<std::uint16_t> slot_of(const LetStmt& stmt) const noexcept;
    [[nodiscard]] std::optional<std::uint16_t> slot_of(const AssignStmt& stmt) const noexcept;
    [[nodiscard]] std::optional<std::uint16_t> slot_of(const VarExpr& expr) const noexcept;
    [[nodiscard]] std::optional<std::uint16_t> function_of(const CallExpr& expr) const noexcept;
    [[nodiscard]] std::optional<std::uint16_t> function_of(const FunctionDecl& decl) const noexcept;
    [[nodiscard]] BuiltinKind builtin_of(const CallExpr& expr) const noexcept;
    [[nodiscard]] std::optional<Type> type_of(const Expr& expr) const noexcept;

private:
    friend class Checker;

    std::vector<FunctionCheckInfo> functions_;
    std::unordered_map<const void*, std::uint16_t> resolved_slots_;
    std::unordered_map<const CallExpr*, std::uint16_t> resolved_calls_;
    std::unordered_map<const CallExpr*, BuiltinKind> resolved_builtins_;
    std::unordered_map<const FunctionDecl*, std::uint16_t> resolved_fn_decls_;
    std::unordered_map<const Expr*, Type> expr_types_;
};

struct CheckResult {
    std::optional<CheckedProgram> checked;
    std::optional<Diagnostic> error;
    std::vector<Diagnostic> errors;

    [[nodiscard]] bool ok() const noexcept {
        return checked.has_value() && errors.empty() && !error.has_value();
    }
};

// Performs two-pass function signature collection, lexical scope resolution
// with type-compatible local slot reuse, static type checking, loop checking,
// conservative definite-return analysis, and multi-error recovery.
[[nodiscard]] CheckResult check_program(const Program& program);

} // namespace tavs

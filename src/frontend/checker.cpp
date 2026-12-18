#include "frontend/checker.hpp"

#include "bytecode/chunk.hpp"
#include "bytecode/module.hpp"
#include "frontend/literal_util.hpp"
#include "vm/decimal_math.hpp"

#include <cmath>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace tavs {

namespace {

constexpr std::size_t kMaxCheckErrors = 20;

std::uint32_t type_key(Type t) noexcept {
    return (static_cast<std::uint32_t>(t.base) << 9u) |
           (static_cast<std::uint32_t>(t.array_depth) << 1u) |
           (t.is_borrowed_view ? 1u : 0u);
}

BuiltinKind classify_builtin(std::string_view name) noexcept {
    if (name == "len")          return BuiltinKind::Len;
    if (name == "push")         return BuiltinKind::Push;
    if (name == "pop")          return BuiltinKind::Pop;
    if (name == "dec_from_int") return BuiltinKind::DecFromInt;
    if (name == "dec_round")    return BuiltinKind::DecRound;
    if (name == "dec_abs")      return BuiltinKind::DecAbs;
    if (name == "dec_to_f64")   return BuiltinKind::DecToF64;
    if (name == "f64_to_dec")   return BuiltinKind::F64ToDec;
    if (name == "int_to_f64")   return BuiltinKind::IntToF64;
    if (name == "f64_to_int")   return BuiltinKind::F64ToInt;
    if (name == "f64_sqrt")     return BuiltinKind::F64Sqrt;
    return BuiltinKind::None;
}

bool is_valid_f64_literal(const std::string& text) noexcept {
    char* end = nullptr;
    const double val = std::strtod(text.c_str(), &end);
    return end == text.c_str() + text.size() && std::isfinite(val);
}

} // namespace

std::optional<std::uint16_t> CheckedProgram::slot_of(const LetStmt& stmt) const noexcept {
    const auto it = resolved_slots_.find(&stmt);
    return (it != resolved_slots_.end()) ? std::optional<std::uint16_t>{it->second} : std::nullopt;
}

std::optional<std::uint16_t> CheckedProgram::slot_of(const AssignStmt& stmt) const noexcept {
    const auto it = resolved_slots_.find(&stmt);
    return (it != resolved_slots_.end()) ? std::optional<std::uint16_t>{it->second} : std::nullopt;
}

std::optional<std::uint16_t> CheckedProgram::slot_of(const VarExpr& expr) const noexcept {
    const auto it = resolved_slots_.find(&expr);
    return (it != resolved_slots_.end()) ? std::optional<std::uint16_t>{it->second} : std::nullopt;
}

std::optional<std::uint16_t> CheckedProgram::function_of(const CallExpr& expr) const noexcept {
    const auto it = resolved_calls_.find(&expr);
    return (it != resolved_calls_.end()) ? std::optional<std::uint16_t>{it->second} : std::nullopt;
}

std::optional<std::uint16_t> CheckedProgram::function_of(const FunctionDecl& decl) const noexcept {
    const auto it = resolved_fn_decls_.find(&decl);
    return (it != resolved_fn_decls_.end()) ? std::optional<std::uint16_t>{it->second}
                                            : std::nullopt;
}

BuiltinKind CheckedProgram::builtin_of(const CallExpr& expr) const noexcept {
    const auto it = resolved_builtins_.find(&expr);
    return (it != resolved_builtins_.end()) ? it->second : BuiltinKind::None;
}

std::optional<Type> CheckedProgram::type_of(const Expr& expr) const noexcept {
    const auto it = expr_types_.find(&expr);
    return (it != expr_types_.end()) ? std::optional<Type>{it->second} : std::nullopt;
}

class Checker {
public:
    CheckResult run(const Program& program) {
        FunctionCheckInfo entry_info;
        entry_info.index = 0;
        entry_info.name = "<entry>";
        entry_info.return_type = Type::Unit();
        result_.functions_.push_back(std::move(entry_info));

        if (program.functions.size() + 1 > Module::kMaxFunctions) {
            record_error(
                ErrorCategory::BytecodeValidation,
                "function count exceeds limit (max 65536 including entry)",
                program.functions.back().name_span);
            return finish();
        }

        // Pass 1: collect all file-scope function signatures, export & @noalloc flags.
        for (const auto& fn : program.functions) {
            if (classify_builtin(fn.name) != BuiltinKind::None) {
                record_error(
                    ErrorCategory::NameResolution,
                    "cannot redefine built-in function '" + fn.name + "'",
                    fn.name_span);
                continue;
            }
            if (fn_by_name_.contains(fn.name)) {
                record_error(
                    ErrorCategory::NameResolution,
                    "duplicate function declaration '" + fn.name + "'",
                    fn.name_span);
                continue;
            }

            std::unordered_set<std::string> seen_params;
            FunctionCheckInfo info;
            info.index = static_cast<std::uint16_t>(result_.functions_.size());
            info.name = fn.name;
            info.return_type = fn.return_type;
            info.is_exported = fn.is_exported;
            info.is_noalloc = fn.is_noalloc;
            bool sig_ok = true;

            if (fn.return_type.is_view()) {
                record_error(
                    ErrorCategory::Type,
                    "borrowed view '" + type_name(fn.return_type) +
                        "' cannot escape via function return",
                    fn.return_type_span);
                sig_ok = false;
            }

            for (const auto& param : fn.params) {
                if (param.type.is_unit()) {
                    record_error(
                        ErrorCategory::Type,
                        "parameter '" + param.name + "' cannot have type unit",
                        param.type_span);
                    sig_ok = false;
                    continue;
                }
                if (!seen_params.insert(param.name).second) {
                    record_error(
                        ErrorCategory::NameResolution,
                        "duplicate parameter name '" + param.name +
                            "' in function '" + fn.name + "'",
                        param.name_span);
                    sig_ok = false;
                    continue;
                }
                info.param_types.push_back(param.type);
            }

            if (info.param_types.size() > Chunk::kMaxLocals) {
                record_error(
                    ErrorCategory::BytecodeValidation,
                    "parameter count exceeds local slot limit",
                    fn.name_span);
                sig_ok = false;
            }

            if (sig_ok) {
                fn_by_name_[fn.name] = info.index;
                result_.resolved_fn_decls_[&fn] = info.index;
                result_.functions_.push_back(std::move(info));
            }
        }

        // Pass 2: check every registered user function body.
        for (const auto& fn : program.functions) {
            const auto it = result_.resolved_fn_decls_.find(&fn);
            if (it != result_.resolved_fn_decls_.end()) {
                check_function_body(fn, it->second);
            }
        }

        // Pass 3: check top-level statements inside synthetic <entry> (index 0).
        current_fn_index_ = 0;
        in_entry_ = true;
        in_noalloc_ = false;
        loop_depth_ = 0;
        free_slots_.clear();
        scopes_.clear();
        push_scope();
        for (const auto& stmt : program.statements) {
            check_stmt(*stmt);
        }
        pop_scope();

        return finish();
    }

private:
    struct LocalBinding {
        std::uint16_t slot = 0;
        Type type = Type::Int();
        bool initialized = false;
        bool reusable = true;
    };

    struct ScopeFrame {
        std::unordered_map<std::string, LocalBinding> bindings;
        std::vector<std::pair<std::uint16_t, Type>> owned_slots;
    };

    CheckResult finish() {
        if (!errors_.empty()) {
            CheckResult res;
            res.error = errors_.front();
            res.errors = std::move(errors_);
            return res;
        }
        return CheckResult{std::move(result_), std::nullopt, {}};
    }

    FunctionCheckInfo& current_fn() noexcept {
        return result_.functions_[current_fn_index_];
    }

    void record_error(ErrorCategory category, std::string message, SourceSpan span) {
        if (errors_.size() < kMaxCheckErrors) {
            errors_.push_back(Diagnostic{category, std::move(message), std::nullopt, span, {}});
        }
    }

    void push_scope() { scopes_.emplace_back(); }

    void pop_scope() {
        if (scopes_.empty()) return;
        for (const auto& [slot, type] : scopes_.back().owned_slots) {
            free_slots_[type_key(type)].push_back(slot);
        }
        scopes_.pop_back();
    }

    std::optional<std::uint16_t> allocate_slot(Type type, SourceSpan span) {
        auto& pool = free_slots_[type_key(type)];
        if (!pool.empty()) {
            const std::uint16_t reused = pool.back();
            pool.pop_back();
            return reused;
        }
        auto& locals = current_fn().local_types;
        if (locals.size() >= Chunk::kMaxLocals) {
            record_error(
                ErrorCategory::BytecodeValidation,
                "local variable capacity exceeded (max 65536 locals)",
                span);
            return std::nullopt;
        }
        const auto slot = static_cast<std::uint16_t>(locals.size());
        locals.push_back(type);
        return slot;
    }

    const LocalBinding* lookup(const std::string& name) const noexcept {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
            const auto found = it->bindings.find(name);
            if (found != it->bindings.end()) {
                return &found->second;
            }
        }
        return nullptr;
    }

    void check_function_body(const FunctionDecl& fn, std::uint16_t fn_index) {
        current_fn_index_ = fn_index;
        in_entry_ = false;
        in_noalloc_ = fn.is_noalloc;
        loop_depth_ = 0;
        free_slots_.clear();
        scopes_.clear();
        push_scope();

        for (const auto& param : fn.params) {
            const auto slot = static_cast<std::uint16_t>(current_fn().local_types.size());
            current_fn().local_types.push_back(param.type);
            scopes_.back().bindings.emplace(
                param.name,
                LocalBinding{slot, param.type, /*initialized=*/true, /*reusable=*/false});
        }

        const auto& body_block = std::get<BlockStmt>(fn.body->node);
        for (const auto& stmt : body_block.statements) {
            check_stmt(*stmt);
        }
        pop_scope();

        if (!fn.return_type.is_unit() && !definitely_returns(*fn.body)) {
            record_error(
                ErrorCategory::Type,
                "function '" + fn.name + "' may exit without returning a value of type " +
                    type_name(fn.return_type),
                fn.name_span);
        }
    }

    void check_stmt(const Stmt& stmt) {
        std::visit(
            [this](const auto& s) {
                using T = std::decay_t<decltype(s)>;
                if constexpr (std::is_same_v<T, LetStmt>) {
                    check_let(s);
                } else if constexpr (std::is_same_v<T, AssignStmt>) {
                    check_assign(s);
                } else if constexpr (std::is_same_v<T, IndexAssignStmt>) {
                    check_index_assign(s);
                } else if constexpr (std::is_same_v<T, PrintStmt>) {
                    check_print(s);
                } else if constexpr (std::is_same_v<T, ExprStmt>) {
                    (void)check_expr(*s.expression, std::nullopt);
                } else if constexpr (std::is_same_v<T, ReturnStmt>) {
                    check_return(s);
                } else if constexpr (std::is_same_v<T, BreakStmt>) {
                    if (loop_depth_ == 0) {
                        record_error(ErrorCategory::Type,
                                     "'break' is only allowed inside a while loop", s.span);
                    }
                } else if constexpr (std::is_same_v<T, ContinueStmt>) {
                    if (loop_depth_ == 0) {
                        record_error(ErrorCategory::Type,
                                     "'continue' is only allowed inside a while loop", s.span);
                    }
                } else if constexpr (std::is_same_v<T, BlockStmt>) {
                    check_block(s);
                } else if constexpr (std::is_same_v<T, IfStmt>) {
                    check_if(s);
                } else if constexpr (std::is_same_v<T, WhileStmt>) {
                    check_while(s);
                }
            },
            stmt.node);
    }

    void check_let(const LetStmt& stmt) {
        const bool duplicate = scopes_.back().bindings.contains(stmt.name);
        if (duplicate) {
            record_error(
                ErrorCategory::NameResolution,
                "variable '" + stmt.name + "' is already declared in this scope",
                stmt.name_span);
        }

        if (stmt.declared_type.has_value() && stmt.declared_type->is_unit()) {
            record_error(
                ErrorCategory::Type,
                "cannot declare variable '" + stmt.name + "' with type unit",
                stmt.type_span);
            return;
        }

        const auto init_type = check_expr(*stmt.initializer, stmt.declared_type);
        if (!init_type.has_value()) {
            return;
        }
        if (init_type->is_unit()) {
            record_error(
                ErrorCategory::Type,
                "cannot declare variable '" + stmt.name + "' with type unit",
                stmt.span);
            return;
        }
        if (stmt.declared_type.has_value() && *init_type != *stmt.declared_type) {
            record_error(
                ErrorCategory::Type,
                "variable '" + stmt.name + "' declared as " + type_name(*stmt.declared_type) +
                    " but initialized with " + type_name(*init_type),
                stmt.span);
            return;
        }
        if (duplicate) return;

        const auto slot = allocate_slot(*init_type, stmt.name_span);
        if (!slot.has_value()) return;
        result_.resolved_slots_[&stmt] = *slot;
        scopes_.back().bindings.emplace(
            stmt.name,
            LocalBinding{*slot, *init_type, /*initialized=*/true, /*reusable=*/true});
        scopes_.back().owned_slots.emplace_back(*slot, *init_type);
    }

    void check_assign(const AssignStmt& stmt) {
        const LocalBinding* binding = lookup(stmt.name);
        if (binding == nullptr) {
            record_error(
                ErrorCategory::NameResolution,
                "cannot assign to undefined variable '" + stmt.name + "'",
                stmt.name_span);
            (void)check_expr(*stmt.value, std::nullopt);
            return;
        }

        const auto rhs_type = check_expr(*stmt.value, binding->type);
        if (!rhs_type.has_value()) return;
        if (*rhs_type != binding->type) {
            record_error(
                ErrorCategory::Type,
                "cannot assign value of type " + type_name(*rhs_type) +
                    " to variable '" + stmt.name + "' of type " + type_name(binding->type),
                stmt.span);
            return;
        }
        result_.resolved_slots_[&stmt] = binding->slot;
    }

    void check_index_assign(const IndexAssignStmt& stmt) {
        const auto target_type = check_expr(*stmt.target, std::nullopt);
        const auto idx_type = check_expr(*stmt.index, Type::Int());
        std::optional<Type> expected_elem;
        if (target_type.has_value()) {
            if (target_type->is_view()) {
                record_error(
                    ErrorCategory::Type,
                    "cannot mutate element of immutable borrowed view '" +
                        type_name(*target_type) + "'",
                    stmt.span);
            } else if (!target_type->is_array()) {
                record_error(
                    ErrorCategory::Type,
                    "cannot index into value of type " + type_name(*target_type),
                    expr_span(*stmt.target));
            } else {
                expected_elem = target_type->element_type();
            }
        }
        if (idx_type.has_value() && !idx_type->is_int()) {
            record_error(
                ErrorCategory::Type,
                "array index must have type int, found " + type_name(*idx_type),
                expr_span(*stmt.index));
        }

        const auto val_type = check_expr(*stmt.value, expected_elem);
        if (expected_elem.has_value() && val_type.has_value() && *val_type != *expected_elem) {
            record_error(
                ErrorCategory::Type,
                "cannot assign element of type " + type_name(*val_type) +
                    " into array of " + type_name(*expected_elem),
                stmt.span);
        }
    }

    void check_print(const PrintStmt& stmt) {
        const auto arg_type = check_expr(*stmt.expression, std::nullopt);
        if (!arg_type.has_value()) return;
        if (arg_type->is_unit()) {
            record_error(
                ErrorCategory::Type,
                "'print' requires a non-unit value, found unit",
                expr_span(*stmt.expression));
        }
    }

    void check_return(const ReturnStmt& stmt) {
        if (in_entry_) {
            record_error(ErrorCategory::Type,
                         "'return' is not allowed at top level outside a function", stmt.span);
            if (stmt.value != nullptr) (void)check_expr(*stmt.value, std::nullopt);
            return;
        }

        const Type expected = current_fn().return_type;
        if (expected.is_unit()) {
            if (stmt.value != nullptr) {
                record_error(ErrorCategory::Type,
                             "unit function '" + current_fn().name + "' cannot return a value",
                             stmt.span);
                (void)check_expr(*stmt.value, std::nullopt);
            }
            return;
        }

        if (stmt.value == nullptr) {
            record_error(ErrorCategory::Type,
                         "function '" + current_fn().name + "' must return a value of type " +
                             type_name(expected),
                         stmt.span);
            return;
        }

        const auto actual = check_expr(*stmt.value, expected);
        if (!actual.has_value()) return;
        if (*actual != expected) {
            record_error(ErrorCategory::Type,
                         "return type mismatch in '" + current_fn().name + "': expected " +
                             type_name(expected) + ", found " + type_name(*actual),
                         expr_span(*stmt.value));
        }
    }

    void check_block(const BlockStmt& stmt) {
        push_scope();
        for (const auto& inner : stmt.statements) {
            check_stmt(*inner);
        }
        pop_scope();
    }

    void check_if(const IfStmt& stmt) {
        const auto cond_type = check_expr(*stmt.condition, Type::Bool());
        if (cond_type.has_value() && !cond_type->is_bool()) {
            record_error(ErrorCategory::Type,
                         "'if' condition must have type bool, found " + type_name(*cond_type),
                         expr_span(*stmt.condition));
        }
        check_stmt(*stmt.then_branch);
        if (stmt.else_branch != nullptr) check_stmt(*stmt.else_branch);
    }

    void check_while(const WhileStmt& stmt) {
        const auto cond_type = check_expr(*stmt.condition, Type::Bool());
        if (cond_type.has_value() && !cond_type->is_bool()) {
            record_error(ErrorCategory::Type,
                         "'while' condition must have type bool, found " + type_name(*cond_type),
                         expr_span(*stmt.condition));
        }
        ++loop_depth_;
        check_stmt(*stmt.body);
        --loop_depth_;
    }

    std::optional<Type> record_type(const Expr& expr, Type type) {
        result_.expr_types_[&expr] = type;
        return type;
    }

    std::optional<Type> check_unary_builtin(const Expr& expr,
                                            const CallExpr& e,
                                            BuiltinKind bk,
                                            Type expected_arg,
                                            Type return_type) {
        if (e.arguments.size() != 1) {
            record_error(ErrorCategory::Type,
                         "built-in '" + e.callee + "' expects 1 argument, got " +
                             std::to_string(e.arguments.size()),
                         e.span);
            return std::nullopt;
        }
        const auto arg_t = check_expr(*e.arguments[0], expected_arg);
        if (!arg_t.has_value()) return std::nullopt;
        if (*arg_t != expected_arg) {
            record_error(ErrorCategory::Type,
                         "'" + e.callee + "' expects " + type_name(expected_arg) +
                             ", found " + type_name(*arg_t),
                         expr_span(*e.arguments[0]));
            return std::nullopt;
        }
        result_.resolved_builtins_[&e] = bk;
        return record_type(expr, return_type);
    }

    std::optional<Type> check_builtin_call(const Expr& expr,
                                           const CallExpr& e,
                                           BuiltinKind bk) {
        switch (bk) {
            case BuiltinKind::Len: {
                if (e.arguments.size() != 1) {
                    record_error(ErrorCategory::Type,
                                 "built-in 'len' expects 1 argument, got " +
                                     std::to_string(e.arguments.size()),
                                 e.span);
                    return std::nullopt;
                }
                const auto arg_t = check_expr(*e.arguments[0], std::nullopt);
                if (!arg_t.has_value()) return std::nullopt;
                if (!arg_t->is_string() && !arg_t->is_array() && !arg_t->is_view()) {
                    record_error(ErrorCategory::Type,
                                 "'len' requires a string, array, or view, found " +
                                     type_name(*arg_t),
                                 expr_span(*e.arguments[0]));
                    return std::nullopt;
                }
                result_.resolved_builtins_[&e] = BuiltinKind::Len;
                return record_type(expr, Type::Int());
            }
            case BuiltinKind::Push: {
                if (in_noalloc_) {
                    record_error(ErrorCategory::Type,
                                 "'push' may allocate and is forbidden inside @noalloc function '" +
                                     current_fn().name + "'",
                                 e.span);
                }
                if (e.arguments.size() != 2) {
                    record_error(ErrorCategory::Type,
                                 "built-in 'push' expects 2 arguments, got " +
                                     std::to_string(e.arguments.size()),
                                 e.span);
                    return std::nullopt;
                }
                const auto arr_t = check_expr(*e.arguments[0], std::nullopt);
                if (!arr_t.has_value()) {
                    (void)check_expr(*e.arguments[1], std::nullopt);
                    return std::nullopt;
                }
                if (!arr_t->is_array()) {
                    record_error(ErrorCategory::Type,
                                 "first argument to 'push' must be an owned array, found " +
                                     type_name(*arr_t),
                                 expr_span(*e.arguments[0]));
                    (void)check_expr(*e.arguments[1], std::nullopt);
                    return std::nullopt;
                }
                const Type elem_t = arr_t->element_type();
                const auto val_t = check_expr(*e.arguments[1], elem_t);
                if (!val_t.has_value()) return std::nullopt;
                if (*val_t != elem_t) {
                    record_error(ErrorCategory::Type,
                                 "cannot push value of type " + type_name(*val_t) +
                                     " into array of " + type_name(elem_t),
                                 expr_span(*e.arguments[1]));
                    return std::nullopt;
                }
                result_.resolved_builtins_[&e] = BuiltinKind::Push;
                return record_type(expr, Type::Unit());
            }
            case BuiltinKind::Pop: {
                if (e.arguments.size() != 1) {
                    record_error(ErrorCategory::Type,
                                 "built-in 'pop' expects 1 argument, got " +
                                     std::to_string(e.arguments.size()),
                                 e.span);
                    return std::nullopt;
                }
                const auto arr_t = check_expr(*e.arguments[0], std::nullopt);
                if (!arr_t.has_value()) return std::nullopt;
                if (!arr_t->is_array()) {
                    record_error(ErrorCategory::Type,
                                 "'pop' requires an owned array, found " + type_name(*arr_t),
                                 expr_span(*e.arguments[0]));
                    return std::nullopt;
                }
                result_.resolved_builtins_[&e] = BuiltinKind::Pop;
                return record_type(expr, arr_t->element_type());
            }
            case BuiltinKind::DecFromInt:
                return check_unary_builtin(expr, e, bk, Type::Int(), Type::Dec());
            case BuiltinKind::DecAbs:
                return check_unary_builtin(expr, e, bk, Type::Dec(), Type::Dec());
            case BuiltinKind::DecToF64:
                return check_unary_builtin(expr, e, bk, Type::Dec(), Type::F64());
            case BuiltinKind::F64ToDec:
                return check_unary_builtin(expr, e, bk, Type::F64(), Type::Dec());
            case BuiltinKind::IntToF64:
                return check_unary_builtin(expr, e, bk, Type::Int(), Type::F64());
            case BuiltinKind::F64ToInt:
                return check_unary_builtin(expr, e, bk, Type::F64(), Type::Int());
            case BuiltinKind::F64Sqrt:
                return check_unary_builtin(expr, e, bk, Type::F64(), Type::F64());
            case BuiltinKind::DecRound: {
                if (e.arguments.size() != 2) {
                    record_error(ErrorCategory::Type,
                                 "built-in 'dec_round' expects 2 arguments (dec, int), got " +
                                     std::to_string(e.arguments.size()),
                                 e.span);
                    return std::nullopt;
                }
                const auto a0 = check_expr(*e.arguments[0], Type::Dec());
                const auto a1 = check_expr(*e.arguments[1], Type::Int());
                if (!a0.has_value() || !a1.has_value()) return std::nullopt;
                if (!a0->is_dec() || !a1->is_int()) {
                    record_error(ErrorCategory::Type,
                                 "'dec_round' expects (dec, int)", e.span);
                    return std::nullopt;
                }
                result_.resolved_builtins_[&e] = BuiltinKind::DecRound;
                return record_type(expr, Type::Dec());
            }
            case BuiltinKind::None:
                return std::nullopt;
        }
        return std::nullopt;
    }

    std::optional<Type> check_expr(const Expr& expr, std::optional<Type> expected) {
        return std::visit(
            [this, &expr, expected](const auto& e) -> std::optional<Type> {
                using T = std::decay_t<decltype(e)>;
                if constexpr (std::is_same_v<T, IntLiteralExpr>) {
                    if (!parse_int64_literal(e.digits, false).has_value()) {
                        record_error(ErrorCategory::Parse,
                                     "integer literal '" + e.digits +
                                         "' is out of signed 64-bit range",
                                     e.span);
                        return std::nullopt;
                    }
                    return record_type(expr, Type::Int());
                } else if constexpr (std::is_same_v<T, DecLiteralExpr>) {
                    if (!parse_dec_literal(e.text, false).has_value()) {
                        record_error(ErrorCategory::Parse,
                                     "decimal literal '" + e.text +
                                         "d' exceeds scale 4 precision or 64-bit range",
                                     e.span);
                        return std::nullopt;
                    }
                    return record_type(expr, Type::Dec());
                } else if constexpr (std::is_same_v<T, F64LiteralExpr>) {
                    if (!is_valid_f64_literal(e.text)) {
                        record_error(ErrorCategory::Parse,
                                     "float literal '" + e.text + "' is out of finite f64 range",
                                     e.span);
                        return std::nullopt;
                    }
                    return record_type(expr, Type::F64());
                } else if constexpr (std::is_same_v<T, BoolLiteralExpr>) {
                    return record_type(expr, Type::Bool());
                } else if constexpr (std::is_same_v<T, StringLiteralExpr>) {
                    if (in_noalloc_) {
                        record_error(ErrorCategory::Type,
                                     "string literal allocates on VM heap inside @noalloc function '" +
                                         current_fn().name + "'",
                                     e.span);
                    }
                    return record_type(expr, Type::String());
                } else if constexpr (std::is_same_v<T, ArrayLiteralExpr>) {
                    if (in_noalloc_) {
                        record_error(ErrorCategory::Type,
                                     "array literal allocates on VM heap inside @noalloc function '" +
                                         current_fn().name + "'",
                                     e.span);
                    }
                    if (e.elements.size() > 65535u) {
                        record_error(ErrorCategory::BytecodeValidation,
                                     "array literal exceeds maximum initial element count (65535)",
                                     e.span);
                        return std::nullopt;
                    }
                    if (e.elements.empty()) {
                        if (expected.has_value() && expected->is_array()) {
                            return record_type(expr, *expected);
                        }
                        record_error(ErrorCategory::Type,
                                     "empty array literal requires a type annotation (e.g. let a: int[] = [];)",
                                     e.span);
                        return std::nullopt;
                    }

                    std::optional<Type> elem_expected;
                    if (expected.has_value() && expected->is_array()) {
                        elem_expected = expected->element_type();
                    }

                    const auto first_type = check_expr(*e.elements[0], elem_expected);
                    if (!first_type.has_value()) {
                        for (std::size_t i = 1; i < e.elements.size(); ++i) {
                            (void)check_expr(*e.elements[i], elem_expected);
                        }
                        return std::nullopt;
                    }
                    if (first_type->is_unit() || first_type->is_view()) {
                        record_error(ErrorCategory::Type,
                                     "array elements cannot have type " + type_name(*first_type),
                                     expr_span(*e.elements[0]));
                        return std::nullopt;
                    }
                    if (first_type->array_depth >= Type::kMaxArrayDepth) {
                        record_error(ErrorCategory::Type,
                                     "array nesting depth exceeds maximum limit", e.span);
                        return std::nullopt;
                    }

                    bool ok = true;
                    for (std::size_t i = 1; i < e.elements.size(); ++i) {
                        const auto elem_t = check_expr(*e.elements[i], *first_type);
                        if (!elem_t.has_value()) {
                            ok = false;
                            continue;
                        }
                        if (*elem_t != *first_type) {
                            record_error(ErrorCategory::Type,
                                         "array elements must have matching types: expected " +
                                             type_name(*first_type) + ", found " + type_name(*elem_t),
                                         expr_span(*e.elements[i]));
                            ok = false;
                        }
                    }
                    if (!ok) return std::nullopt;
                    return record_type(expr, Type::ArrayOf(*first_type));
                } else if constexpr (std::is_same_v<T, IndexExpr>) {
                    const auto target_t = check_expr(*e.target, std::nullopt);
                    const auto idx_t = check_expr(*e.index, Type::Int());
                    if (idx_t.has_value() && !idx_t->is_int()) {
                        record_error(ErrorCategory::Type,
                                     "index must have type int, found " + type_name(*idx_t),
                                     expr_span(*e.index));
                    }
                    if (!target_t.has_value()) return std::nullopt;
                    if (!target_t->is_array() && !target_t->is_view()) {
                        record_error(ErrorCategory::Type,
                                     "cannot index into value of type " + type_name(*target_t),
                                     expr_span(*e.target));
                        return std::nullopt;
                    }
                    return record_type(expr, target_t->element_type());
                } else if constexpr (std::is_same_v<T, VarExpr>) {
                    const LocalBinding* binding = lookup(e.name);
                    if (binding == nullptr) {
                        record_error(ErrorCategory::NameResolution,
                                     "undefined variable '" + e.name + "'", e.span);
                        return std::nullopt;
                    }
                    if (!binding->initialized) {
                        record_error(ErrorCategory::NameResolution,
                                     "variable '" + e.name + "' is not initialized", e.span);
                        return std::nullopt;
                    }
                    result_.resolved_slots_[&e] = binding->slot;
                    return record_type(expr, binding->type);
                } else if constexpr (std::is_same_v<T, GroupingExpr>) {
                    const auto inner = check_expr(*e.inner, expected);
                    if (!inner.has_value()) return std::nullopt;
                    if (inner->is_unit()) {
                        record_error(ErrorCategory::Type,
                                     "unit expression cannot be parenthesized as a value", e.span);
                        return std::nullopt;
                    }
                    return record_type(expr, *inner);
                } else if constexpr (std::is_same_v<T, UnaryExpr>) {
                    if (e.op == UnaryOp::Negate) {
                        if (const auto* lit = std::get_if<IntLiteralExpr>(&e.operand->node)) {
                            if (!parse_int64_literal(lit->digits, true).has_value()) {
                                record_error(ErrorCategory::Parse,
                                             "integer literal '-" + lit->digits +
                                                 "' is out of signed 64-bit range",
                                             e.span);
                                return std::nullopt;
                            }
                            record_type(*e.operand, Type::Int());
                            return record_type(expr, Type::Int());
                        }
                        if (const auto* dlit = std::get_if<DecLiteralExpr>(&e.operand->node)) {
                            if (!parse_dec_literal(dlit->text, true).has_value()) {
                                record_error(ErrorCategory::Parse,
                                             "decimal literal '-" + dlit->text +
                                                 "d' exceeds scale 4 precision or 64-bit range",
                                             e.span);
                                return std::nullopt;
                            }
                            record_type(*e.operand, Type::Dec());
                            return record_type(expr, Type::Dec());
                        }
                    }

                    const auto operand_type = check_expr(*e.operand, std::nullopt);
                    if (!operand_type.has_value()) return std::nullopt;
                    if (e.op == UnaryOp::Negate) {
                        if (operand_type->is_int() || operand_type->is_dec() || operand_type->is_f64()) {
                            return record_type(expr, *operand_type);
                        }
                        record_error(ErrorCategory::Type,
                                     "unary '-' requires an int, dec, or f64 operand, found " +
                                         type_name(*operand_type),
                                     e.span);
                        return std::nullopt;
                    }
                    if (!operand_type->is_bool()) {
                        record_error(ErrorCategory::Type,
                                     "unary '!' requires a bool operand, found " +
                                         type_name(*operand_type),
                                     e.span);
                        return std::nullopt;
                    }
                    return record_type(expr, Type::Bool());
                } else if constexpr (std::is_same_v<T, BinaryExpr>) {
                    const auto left = check_expr(*e.left, std::nullopt);
                    const auto right = check_expr(*e.right, std::nullopt);
                    if (!left.has_value() || !right.has_value()) return std::nullopt;

                    const std::string op_sym(binary_op_symbol(e.op));
                    switch (e.op) {
                        case BinaryOp::Add:
                            if (left->is_int() && right->is_int()) return record_type(expr, Type::Int());
                            if (left->is_dec() && right->is_dec()) return record_type(expr, Type::Dec());
                            if (left->is_f64() && right->is_f64()) return record_type(expr, Type::F64());
                            if (left->is_string() && right->is_string()) {
                                if (in_noalloc_) {
                                    record_error(ErrorCategory::Type,
                                                 "string concatenation allocates on VM heap inside @noalloc function '" +
                                                     current_fn().name + "'",
                                                 e.span);
                                }
                                return record_type(expr, Type::String());
                            }
                            record_error(ErrorCategory::Type,
                                         "'+' requires matching int, dec, f64, or string operands (found " +
                                             type_name(*left) + " and " + type_name(*right) + ")",
                                         e.span);
                            return std::nullopt;

                        case BinaryOp::Sub:
                        case BinaryOp::Mul:
                        case BinaryOp::Div:
                            if (*left == *right &&
                                (left->is_int() || left->is_dec() || left->is_f64())) {
                                return record_type(expr, *left);
                            }
                            record_error(ErrorCategory::Type,
                                         "'" + op_sym + "' requires two int, dec, or f64 operands of the same type",
                                         e.span);
                            return std::nullopt;

                        case BinaryOp::Mod:
                            if (!left->is_int() || !right->is_int()) {
                                record_error(ErrorCategory::Type,
                                             "'%' requires two int operands", e.span);
                                return std::nullopt;
                            }
                            return record_type(expr, Type::Int());

                        case BinaryOp::Less:
                        case BinaryOp::LessEqual:
                        case BinaryOp::Greater:
                        case BinaryOp::GreaterEqual:
                            if (*left == *right &&
                                (left->is_int() || left->is_dec() || left->is_f64())) {
                                return record_type(expr, Type::Bool());
                            }
                            record_error(ErrorCategory::Type,
                                         "'" + op_sym + "' requires two int, dec, or f64 operands of the same type",
                                         e.span);
                            return std::nullopt;

                        case BinaryOp::Equal:
                        case BinaryOp::NotEqual:
                            if (*left != *right || left->is_unit() || left->is_view()) {
                                record_error(ErrorCategory::Type,
                                             "'" + op_sym + "' requires two operands of the same value type",
                                             e.span);
                                return std::nullopt;
                            }
                            return record_type(expr, Type::Bool());

                        case BinaryOp::LogicalAnd:
                        case BinaryOp::LogicalOr:
                            if (!left->is_bool() || !right->is_bool()) {
                                record_error(ErrorCategory::Type,
                                             "'" + op_sym + "' requires two bool operands", e.span);
                                return std::nullopt;
                            }
                            return record_type(expr, Type::Bool());
                    }
                    return std::nullopt;
                } else if constexpr (std::is_same_v<T, CallExpr>) {
                    const BuiltinKind bk = classify_builtin(e.callee);
                    if (bk != BuiltinKind::None) {
                        return check_builtin_call(expr, e, bk);
                    }

                    const auto found = fn_by_name_.find(e.callee);
                    if (found == fn_by_name_.end()) {
                        record_error(ErrorCategory::NameResolution,
                                     "call to unknown function '" + e.callee + "'", e.callee_span);
                        for (const auto& arg : e.arguments) (void)check_expr(*arg, std::nullopt);
                        return std::nullopt;
                    }

                    const std::uint16_t fn_index = found->second;
                    const FunctionCheckInfo& callee_info = result_.functions_[fn_index];
                    if (in_noalloc_ && !callee_info.is_noalloc) {
                        record_error(ErrorCategory::Type,
                                     "@noalloc function '" + current_fn().name +
                                         "' cannot call allocating function '" + callee_info.name + "'",
                                     e.span);
                    }

                    if (e.arguments.size() != callee_info.param_types.size()) {
                        record_error(ErrorCategory::Type,
                                     "function '" + e.callee + "' expects " +
                                         std::to_string(callee_info.param_types.size()) +
                                         " argument(s), got " + std::to_string(e.arguments.size()),
                                     e.span);
                        for (const auto& arg : e.arguments) (void)check_expr(*arg, std::nullopt);
                        return std::nullopt;
                    }

                    bool args_ok = true;
                    for (std::size_t i = 0; i < e.arguments.size(); ++i) {
                        const auto arg_type = check_expr(*e.arguments[i], callee_info.param_types[i]);
                        if (!arg_type.has_value()) {
                            args_ok = false;
                            continue;
                        }
                        if (*arg_type != callee_info.param_types[i]) {
                            record_error(ErrorCategory::Type,
                                         "argument " + std::to_string(i + 1) + " of '" + e.callee +
                                             "' expects " + type_name(callee_info.param_types[i]) +
                                             ", found " + type_name(*arg_type),
                                         expr_span(*e.arguments[i]));
                            args_ok = false;
                        }
                    }

                    if (!args_ok) return std::nullopt;
                    result_.resolved_calls_[&e] = fn_index;
                    return record_type(expr, callee_info.return_type);
                }
            },
            expr.node);
    }

    CheckedProgram result_;
    std::unordered_map<std::string, std::uint16_t> fn_by_name_;
    std::vector<ScopeFrame> scopes_;
    std::unordered_map<std::uint32_t, std::vector<std::uint16_t>> free_slots_;
    std::uint16_t current_fn_index_ = 0;
    std::size_t loop_depth_ = 0;
    bool in_entry_ = true;
    bool in_noalloc_ = false;
    std::vector<Diagnostic> errors_;
};

CheckResult check_program(const Program& program) {
    Checker checker;
    return checker.run(program);
}

} // namespace tavs

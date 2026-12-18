#include "frontend/compiler.hpp"

#include "bytecode/opcode.hpp"
#include "bytecode/optimizer.hpp"
#include "frontend/lexer.hpp"
#include "frontend/literal_util.hpp"
#include "vm/checked_math.hpp"
#include "vm/decimal_math.hpp"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace tavs {

namespace {

std::optional<double> parse_f64_value(const std::string& text) noexcept {
    char* end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(v)) {
        return std::nullopt;
    }
    return v;
}

// Safe compile-time constant folder (preserves short-circuit semantics,
// leaves trapping int/dec overflow & div-by-zero unfolded, and uses the exact
// same decimal_math.hpp Half-to-Even rounding as the VM and native backend).
std::optional<Constant> try_fold_constant(const Expr& expr) {
    return std::visit(
        [](const auto& e) -> std::optional<Constant> {
            using T = std::decay_t<decltype(e)>;
            if constexpr (std::is_same_v<T, IntLiteralExpr>) {
                const auto parsed = parse_int64_literal(e.digits, false);
                return parsed.has_value() ? std::optional<Constant>{Constant::from_int(*parsed)}
                                          : std::nullopt;
            } else if constexpr (std::is_same_v<T, DecLiteralExpr>) {
                const auto parsed = parse_dec_literal(e.text, false);
                return parsed.has_value() ? std::optional<Constant>{Constant::from_dec(*parsed)}
                                          : std::nullopt;
            } else if constexpr (std::is_same_v<T, F64LiteralExpr>) {
                const auto parsed = parse_f64_value(e.text);
                return parsed.has_value() ? std::optional<Constant>{Constant::from_f64(*parsed)}
                                          : std::nullopt;
            } else if constexpr (std::is_same_v<T, BoolLiteralExpr>) {
                return Constant::from_bool(e.value);
            } else if constexpr (std::is_same_v<T, StringLiteralExpr>) {
                return Constant::from_string(e.value);
            } else if constexpr (std::is_same_v<T, GroupingExpr>) {
                return try_fold_constant(*e.inner);
            } else if constexpr (std::is_same_v<T, UnaryExpr>) {
                if (e.op == UnaryOp::Negate) {
                    if (const auto* lit = std::get_if<IntLiteralExpr>(&e.operand->node)) {
                        const auto parsed = parse_int64_literal(lit->digits, true);
                        return parsed.has_value()
                                   ? std::optional<Constant>{Constant::from_int(*parsed)}
                                   : std::nullopt;
                    }
                    if (const auto* dlit = std::get_if<DecLiteralExpr>(&e.operand->node)) {
                        const auto parsed = parse_dec_literal(dlit->text, true);
                        return parsed.has_value()
                                   ? std::optional<Constant>{Constant::from_dec(*parsed)}
                                   : std::nullopt;
                    }
                    const auto inner = try_fold_constant(*e.operand);
                    if (!inner.has_value()) return std::nullopt;
                    if (inner->is_int()) {
                        const MathResult res = checked_neg(inner->as_int());
                        return res.ok() ? std::optional<Constant>{Constant::from_int(res.value)}
                                        : std::nullopt;
                    }
                    if (inner->is_dec()) {
                        const MathResult res = dec_neg(inner->as_dec_raw());
                        return res.ok() ? std::optional<Constant>{Constant::from_dec(res.value)}
                                        : std::nullopt;
                    }
                    if (inner->is_f64()) {
                        return Constant::from_f64(-inner->as_f64());
                    }
                    return std::nullopt;
                }
                const auto inner = try_fold_constant(*e.operand);
                if (!inner.has_value() || !inner->is_bool()) return std::nullopt;
                return Constant::from_bool(!inner->as_bool());
            } else if constexpr (std::is_same_v<T, BinaryExpr>) {
                if (e.op == BinaryOp::LogicalAnd) {
                    const auto left = try_fold_constant(*e.left);
                    if (!left.has_value() || !left->is_bool()) return std::nullopt;
                    if (!left->as_bool()) return Constant::from_bool(false);
                    return try_fold_constant(*e.right);
                }
                if (e.op == BinaryOp::LogicalOr) {
                    const auto left = try_fold_constant(*e.left);
                    if (!left.has_value() || !left->is_bool()) return std::nullopt;
                    if (left->as_bool()) return Constant::from_bool(true);
                    return try_fold_constant(*e.right);
                }

                const auto left = try_fold_constant(*e.left);
                const auto right = try_fold_constant(*e.right);
                if (!left.has_value() || !right.has_value()) return std::nullopt;

                if (e.op == BinaryOp::Add && left->is_string() && right->is_string()) {
                    return Constant::from_string(left->as_string() + right->as_string());
                }
                if (e.op == BinaryOp::Equal || e.op == BinaryOp::NotEqual) {
                    if (left->is_f64() && right->is_f64()) {
                        const bool eq = (left->as_f64() == right->as_f64());
                        return Constant::from_bool(e.op == BinaryOp::Equal ? eq : !eq);
                    }
                    const bool eq = (*left == *right);
                    return Constant::from_bool(e.op == BinaryOp::Equal ? eq : !eq);
                }

                if (left->is_int() && right->is_int()) {
                    const std::int64_t l = left->as_int();
                    const std::int64_t r = right->as_int();
                    switch (e.op) {
                        case BinaryOp::Add: { const auto res = checked_add(l, r); return res.ok() ? std::optional<Constant>{Constant::from_int(res.value)} : std::nullopt; }
                        case BinaryOp::Sub: { const auto res = checked_sub(l, r); return res.ok() ? std::optional<Constant>{Constant::from_int(res.value)} : std::nullopt; }
                        case BinaryOp::Mul: { const auto res = checked_mul(l, r); return res.ok() ? std::optional<Constant>{Constant::from_int(res.value)} : std::nullopt; }
                        case BinaryOp::Div: { const auto res = checked_div(l, r); return res.ok() ? std::optional<Constant>{Constant::from_int(res.value)} : std::nullopt; }
                        case BinaryOp::Mod: { const auto res = checked_mod(l, r); return res.ok() ? std::optional<Constant>{Constant::from_int(res.value)} : std::nullopt; }
                        case BinaryOp::Less:         return Constant::from_bool(l < r);
                        case BinaryOp::LessEqual:    return Constant::from_bool(l <= r);
                        case BinaryOp::Greater:      return Constant::from_bool(l > r);
                        case BinaryOp::GreaterEqual: return Constant::from_bool(l >= r);
                        default: return std::nullopt;
                    }
                }

                if (left->is_dec() && right->is_dec()) {
                    const std::int64_t l = left->as_dec_raw();
                    const std::int64_t r = right->as_dec_raw();
                    switch (e.op) {
                        case BinaryOp::Add: { const auto res = dec_add(l, r); return res.ok() ? std::optional<Constant>{Constant::from_dec(res.value)} : std::nullopt; }
                        case BinaryOp::Sub: { const auto res = dec_sub(l, r); return res.ok() ? std::optional<Constant>{Constant::from_dec(res.value)} : std::nullopt; }
                        case BinaryOp::Mul: { const auto res = dec_mul(l, r); return res.ok() ? std::optional<Constant>{Constant::from_dec(res.value)} : std::nullopt; }
                        case BinaryOp::Div: { const auto res = dec_div(l, r); return res.ok() ? std::optional<Constant>{Constant::from_dec(res.value)} : std::nullopt; }
                        case BinaryOp::Less:         return Constant::from_bool(l < r);
                        case BinaryOp::LessEqual:    return Constant::from_bool(l <= r);
                        case BinaryOp::Greater:      return Constant::from_bool(l > r);
                        case BinaryOp::GreaterEqual: return Constant::from_bool(l >= r);
                        default: return std::nullopt;
                    }
                }

                if (left->is_f64() && right->is_f64()) {
                    const double l = left->as_f64();
                    const double r = right->as_f64();
                    switch (e.op) {
                        case BinaryOp::Add:          return Constant::from_f64(l + r);
                        case BinaryOp::Sub:          return Constant::from_f64(l - r);
                        case BinaryOp::Mul:          return Constant::from_f64(l * r);
                        case BinaryOp::Div:          return Constant::from_f64(l / r);
                        case BinaryOp::Less:         return Constant::from_bool(l < r);
                        case BinaryOp::LessEqual:    return Constant::from_bool(l <= r);
                        case BinaryOp::Greater:      return Constant::from_bool(l > r);
                        case BinaryOp::GreaterEqual: return Constant::from_bool(l >= r);
                        default: return std::nullopt;
                    }
                }

                return std::nullopt;
            } else {
                return std::nullopt;
            }
        },
        expr.node);
}

class FunctionCompiler {
public:
    FunctionCompiler(const CheckedProgram& checked, Chunk& chunk, bool optimize)
        : checked_(checked), chunk_(chunk), optimize_(optimize) {}

    bool compile_statements(const std::vector<StmtPtr>& statements) {
        for (const auto& stmt : statements) {
            if (!compile_stmt(*stmt)) return false;
            if (definitely_exits_block(*stmt)) break;
        }
        return true;
    }

    [[nodiscard]] std::optional<Diagnostic>& error() noexcept { return error_; }

private:
    struct LoopContext {
        std::size_t continue_target = 0;
        std::vector<std::size_t> break_jumps;
    };

    bool patch_jump_or_fail(std::size_t operand_offset,
                            std::size_t target_offset,
                            SourceSpan span) {
        if (!chunk_.patch_jump(operand_offset, target_offset)) {
            error_ = Diagnostic{ErrorCategory::BytecodeValidation,
                                "bytecode jump target exceeds 32-bit range",
                                std::nullopt, span, {}};
            return false;
        }
        return true;
    }

    bool emit_constant(Constant value, SourceSpan span) {
        const auto index = chunk_.add_constant(std::move(value));
        if (!index.has_value()) {
            error_ = Diagnostic{ErrorCategory::BytecodeValidation,
                                "constant table capacity exceeded (max 65536 constants)",
                                std::nullopt, span, {}};
            return false;
        }
        chunk_.emit_const(*index, span);
        return true;
    }

    bool compile_stmt(const Stmt& stmt) {
        return std::visit(
            [this](const auto& s) -> bool {
                using T = std::decay_t<decltype(s)>;
                if constexpr (std::is_same_v<T, LetStmt>) {
                    const auto slot = checked_.slot_of(s);
                    if (!slot.has_value()) {
                        error_ = Diagnostic{ErrorCategory::NameResolution,
                                            "internal compiler error: missing resolved slot for let '" + s.name + "'",
                                            std::nullopt, s.name_span, {}};
                        return false;
                    }
                    if (!compile_expr(*s.initializer)) return false;
                    chunk_.emit_store_local(*slot, s.span);
                    return true;
                } else if constexpr (std::is_same_v<T, AssignStmt>) {
                    const auto slot = checked_.slot_of(s);
                    if (!slot.has_value()) {
                        error_ = Diagnostic{ErrorCategory::NameResolution,
                                            "internal compiler error: missing resolved slot for assign '" + s.name + "'",
                                            std::nullopt, s.name_span, {}};
                        return false;
                    }
                    if (!compile_expr(*s.value)) return false;
                    chunk_.emit_store_local(*slot, s.span);
                    return true;
                } else if constexpr (std::is_same_v<T, IndexAssignStmt>) {
                    if (!compile_expr(*s.target)) return false;
                    if (!compile_expr(*s.index)) return false;
                    if (!compile_expr(*s.value)) return false;
                    chunk_.emit_op(OpCode::ARRAY_SET, s.span);
                    return true;
                } else if constexpr (std::is_same_v<T, PrintStmt>) {
                    if (!compile_expr(*s.expression)) return false;
                    chunk_.emit_op(OpCode::PRINT, s.span);
                    return true;
                } else if constexpr (std::is_same_v<T, ExprStmt>) {
                    if (!compile_expr(*s.expression)) return false;
                    const auto expr_type = checked_.type_of(*s.expression);
                    if (!expr_type.has_value() || !expr_type->is_unit()) {
                        chunk_.emit_op(OpCode::POP, s.span);
                    }
                    return true;
                } else if constexpr (std::is_same_v<T, ReturnStmt>) {
                    if (s.value != nullptr) {
                        if (!compile_expr(*s.value)) return false;
                        chunk_.emit_op(OpCode::RET_VALUE, s.span);
                    } else {
                        chunk_.emit_op(OpCode::RET_VOID, s.span);
                    }
                    return true;
                } else if constexpr (std::is_same_v<T, BreakStmt>) {
                    if (loops_.empty()) {
                        error_ = Diagnostic{ErrorCategory::Type,
                                            "internal compiler error: 'break' outside loop",
                                            std::nullopt, s.span, {}};
                        return false;
                    }
                    loops_.back().break_jumps.push_back(chunk_.emit_jump(OpCode::JUMP, s.span));
                    return true;
                } else if constexpr (std::is_same_v<T, ContinueStmt>) {
                    if (loops_.empty()) {
                        error_ = Diagnostic{ErrorCategory::Type,
                                            "internal compiler error: 'continue' outside loop",
                                            std::nullopt, s.span, {}};
                        return false;
                    }
                    if (!chunk_.emit_jump_to(OpCode::JUMP, loops_.back().continue_target, s.span)) {
                        error_ = Diagnostic{ErrorCategory::BytecodeValidation,
                                            "bytecode jump target exceeds 32-bit range",
                                            std::nullopt, s.span, {}};
                        return false;
                    }
                    return true;
                } else if constexpr (std::is_same_v<T, BlockStmt>) {
                    return compile_statements(s.statements);
                } else if constexpr (std::is_same_v<T, IfStmt>) {
                    if (!compile_expr(*s.condition)) return false;
                    const std::size_t jump_if_false =
                        chunk_.emit_jump(OpCode::JUMP_IF_FALSE, expr_span(*s.condition));
                    if (!compile_stmt(*s.then_branch)) return false;
                    if (s.else_branch == nullptr) {
                        return patch_jump_or_fail(jump_if_false, chunk_.code().size(), s.span);
                    }
                    if (definitely_exits_block(*s.then_branch)) {
                        if (!patch_jump_or_fail(jump_if_false, chunk_.code().size(), s.span)) return false;
                        return compile_stmt(*s.else_branch);
                    }
                    const std::size_t jump_over_else = chunk_.emit_jump(OpCode::JUMP, s.span);
                    if (!patch_jump_or_fail(jump_if_false, chunk_.code().size(), s.span)) return false;
                    if (!compile_stmt(*s.else_branch)) return false;
                    return patch_jump_or_fail(jump_over_else, chunk_.code().size(), s.span);
                } else if constexpr (std::is_same_v<T, WhileStmt>) {
                    const std::size_t loop_start = chunk_.code().size();
                    if (!compile_expr(*s.condition)) return false;
                    const std::size_t exit_jump =
                        chunk_.emit_jump(OpCode::JUMP_IF_FALSE, expr_span(*s.condition));

                    loops_.push_back(LoopContext{loop_start, {}});
                    const bool body_ok = compile_stmt(*s.body);
                    LoopContext ctx = std::move(loops_.back());
                    loops_.pop_back();
                    if (!body_ok) return false;

                    if (!definitely_exits_block(*s.body)) {
                        if (!chunk_.emit_jump_to(OpCode::JUMP, loop_start, s.span)) {
                            error_ = Diagnostic{ErrorCategory::BytecodeValidation,
                                                "bytecode jump target exceeds 32-bit range",
                                                std::nullopt, s.span, {}};
                            return false;
                        }
                    }

                    const std::size_t loop_end = chunk_.code().size();
                    if (!patch_jump_or_fail(exit_jump, loop_end, s.span)) return false;
                    for (std::size_t brk : ctx.break_jumps) {
                        if (!patch_jump_or_fail(brk, loop_end, s.span)) return false;
                    }
                    return true;
                }
            },
            stmt.node);
    }

    bool compile_expr(const Expr& expr) {
        if (optimize_) {
            if (auto folded = try_fold_constant(expr); folded.has_value()) {
                return emit_constant(std::move(*folded), expr_span(expr));
            }
        }

        return std::visit(
            [this, &expr](const auto& e) -> bool {
                using T = std::decay_t<decltype(e)>;
                if constexpr (std::is_same_v<T, IntLiteralExpr>) {
                    const auto parsed = parse_int64_literal(e.digits, false);
                    if (!parsed.has_value()) {
                        error_ = Diagnostic{ErrorCategory::Parse,
                                            "integer literal '" + e.digits + "' is out of signed 64-bit range",
                                            std::nullopt, e.span, {}};
                        return false;
                    }
                    return emit_constant(Constant::from_int(*parsed), e.span);
                } else if constexpr (std::is_same_v<T, DecLiteralExpr>) {
                    const auto parsed = parse_dec_literal(e.text, false);
                    if (!parsed.has_value()) {
                        error_ = Diagnostic{ErrorCategory::Parse,
                                            "decimal literal '" + e.text + "d' out of range",
                                            std::nullopt, e.span, {}};
                        return false;
                    }
                    return emit_constant(Constant::from_dec(*parsed), e.span);
                } else if constexpr (std::is_same_v<T, F64LiteralExpr>) {
                    const auto parsed = parse_f64_value(e.text);
                    if (!parsed.has_value()) {
                        error_ = Diagnostic{ErrorCategory::Parse,
                                            "float literal '" + e.text + "' out of range",
                                            std::nullopt, e.span, {}};
                        return false;
                    }
                    return emit_constant(Constant::from_f64(*parsed), e.span);
                } else if constexpr (std::is_same_v<T, BoolLiteralExpr>) {
                    return emit_constant(Constant::from_bool(e.value), e.span);
                } else if constexpr (std::is_same_v<T, StringLiteralExpr>) {
                    return emit_constant(Constant::from_string(e.value), e.span);
                } else if constexpr (std::is_same_v<T, ArrayLiteralExpr>) {
                    for (const auto& elem : e.elements) {
                        if (!compile_expr(*elem)) return false;
                    }
                    chunk_.emit_new_array(static_cast<std::uint16_t>(e.elements.size()), e.span);
                    return true;
                } else if constexpr (std::is_same_v<T, IndexExpr>) {
                    if (!compile_expr(*e.target)) return false;
                    if (!compile_expr(*e.index)) return false;
                    const auto target_t = checked_.type_of(*e.target);
                    chunk_.emit_op(
                        (target_t.has_value() && target_t->is_view())
                            ? OpCode::VIEW_GET
                            : OpCode::ARRAY_GET,
                        e.span);
                    return true;
                } else if constexpr (std::is_same_v<T, VarExpr>) {
                    const auto slot = checked_.slot_of(e);
                    if (!slot.has_value()) {
                        error_ = Diagnostic{ErrorCategory::NameResolution,
                                            "internal compiler error: missing resolved slot for variable '" + e.name + "'",
                                            std::nullopt, e.span, {}};
                        return false;
                    }
                    chunk_.emit_load_local(*slot, e.span);
                    return true;
                } else if constexpr (std::is_same_v<T, GroupingExpr>) {
                    return compile_expr(*e.inner);
                } else if constexpr (std::is_same_v<T, UnaryExpr>) {
                    if (e.op == UnaryOp::Negate) {
                        if (const auto* lit = std::get_if<IntLiteralExpr>(&e.operand->node)) {
                            const auto parsed = parse_int64_literal(lit->digits, true);
                            if (!parsed.has_value()) {
                                error_ = Diagnostic{ErrorCategory::Parse,
                                                    "integer literal '-" + lit->digits + "' out of range",
                                                    std::nullopt, e.span, {}};
                                return false;
                            }
                            return emit_constant(Constant::from_int(*parsed), e.span);
                        }
                        if (const auto* dlit = std::get_if<DecLiteralExpr>(&e.operand->node)) {
                            const auto parsed = parse_dec_literal(dlit->text, true);
                            if (!parsed.has_value()) {
                                error_ = Diagnostic{ErrorCategory::Parse,
                                                    "decimal literal '-" + dlit->text + "d' out of range",
                                                    std::nullopt, e.span, {}};
                                return false;
                            }
                            return emit_constant(Constant::from_dec(*parsed), e.span);
                        }
                    }

                    if (!compile_expr(*e.operand)) return false;
                    if (e.op == UnaryOp::LogicalNot) {
                        chunk_.emit_op(OpCode::NOT, e.span);
                    } else {
                        const auto op_t = checked_.type_of(*e.operand);
                        if (op_t.has_value() && op_t->is_dec()) {
                            chunk_.emit_op(OpCode::DEC_NEG, e.span);
                        } else if (op_t.has_value() && op_t->is_f64()) {
                            chunk_.emit_op(OpCode::F64_NEG, e.span);
                        } else {
                            chunk_.emit_op(OpCode::NEG, e.span);
                        }
                    }
                    return true;
                } else if constexpr (std::is_same_v<T, BinaryExpr>) {
                    if (e.op == BinaryOp::LogicalAnd) {
                        if (!compile_expr(*e.left)) return false;
                        const std::size_t jump_false =
                            chunk_.emit_jump(OpCode::JUMP_IF_FALSE, e.op_span);
                        if (!compile_expr(*e.right)) return false;
                        const std::size_t jump_end = chunk_.emit_jump(OpCode::JUMP, e.op_span);
                        if (!patch_jump_or_fail(jump_false, chunk_.code().size(), e.span)) return false;
                        if (!emit_constant(Constant::from_bool(false), e.op_span)) return false;
                        return patch_jump_or_fail(jump_end, chunk_.code().size(), e.span);
                    }
                    if (e.op == BinaryOp::LogicalOr) {
                        if (!compile_expr(*e.left)) return false;
                        const std::size_t jump_eval_rhs =
                            chunk_.emit_jump(OpCode::JUMP_IF_FALSE, e.op_span);
                        if (!emit_constant(Constant::from_bool(true), e.op_span)) return false;
                        const std::size_t jump_end = chunk_.emit_jump(OpCode::JUMP, e.op_span);
                        if (!patch_jump_or_fail(jump_eval_rhs, chunk_.code().size(), e.span)) return false;
                        if (!compile_expr(*e.right)) return false;
                        return patch_jump_or_fail(jump_end, chunk_.code().size(), e.span);
                    }

                    if (!compile_expr(*e.left)) return false;
                    if (!compile_expr(*e.right)) return false;

                    const auto lhs_t = checked_.type_of(*e.left);
                    if (e.op == BinaryOp::Equal) {
                        chunk_.emit_op(OpCode::EQ, e.span);
                        return true;
                    }
                    if (e.op == BinaryOp::NotEqual) {
                        chunk_.emit_op(OpCode::NE, e.span);
                        return true;
                    }

                    if (lhs_t.has_value() && lhs_t->is_string() && e.op == BinaryOp::Add) {
                        chunk_.emit_op(OpCode::CONCAT, e.span);
                        return true;
                    }

                    if (lhs_t.has_value() && lhs_t->is_dec()) {
                        OpCode op = OpCode::DEC_ADD;
                        switch (e.op) {
                            case BinaryOp::Add:          op = OpCode::DEC_ADD; break;
                            case BinaryOp::Sub:          op = OpCode::DEC_SUB; break;
                            case BinaryOp::Mul:          op = OpCode::DEC_MUL; break;
                            case BinaryOp::Div:          op = OpCode::DEC_DIV; break;
                            case BinaryOp::Less:         op = OpCode::DEC_LT; break;
                            case BinaryOp::LessEqual:    op = OpCode::DEC_LE; break;
                            case BinaryOp::Greater:      op = OpCode::DEC_GT; break;
                            case BinaryOp::GreaterEqual: op = OpCode::DEC_GE; break;
                            default: break;
                        }
                        chunk_.emit_op(op, e.span);
                        return true;
                    }

                    if (lhs_t.has_value() && lhs_t->is_f64()) {
                        OpCode op = OpCode::F64_ADD;
                        switch (e.op) {
                            case BinaryOp::Add:          op = OpCode::F64_ADD; break;
                            case BinaryOp::Sub:          op = OpCode::F64_SUB; break;
                            case BinaryOp::Mul:          op = OpCode::F64_MUL; break;
                            case BinaryOp::Div:          op = OpCode::F64_DIV; break;
                            case BinaryOp::Less:         op = OpCode::F64_LT; break;
                            case BinaryOp::LessEqual:    op = OpCode::F64_LE; break;
                            case BinaryOp::Greater:      op = OpCode::F64_GT; break;
                            case BinaryOp::GreaterEqual: op = OpCode::F64_GE; break;
                            default: break;
                        }
                        chunk_.emit_op(op, e.span);
                        return true;
                    }

                    OpCode op = OpCode::ADD;
                    switch (e.op) {
                        case BinaryOp::Add:          op = OpCode::ADD; break;
                        case BinaryOp::Sub:          op = OpCode::SUB; break;
                        case BinaryOp::Mul:          op = OpCode::MUL; break;
                        case BinaryOp::Div:          op = OpCode::DIV; break;
                        case BinaryOp::Mod:          op = OpCode::MOD; break;
                        case BinaryOp::Less:         op = OpCode::LT; break;
                        case BinaryOp::LessEqual:    op = OpCode::LE; break;
                        case BinaryOp::Greater:      op = OpCode::GT; break;
                        case BinaryOp::GreaterEqual: op = OpCode::GE; break;
                        default: break;
                    }
                    chunk_.emit_op(op, e.span);
                    return true;
                } else if constexpr (std::is_same_v<T, CallExpr>) {
                    const BuiltinKind builtin = checked_.builtin_of(e);
                    if (builtin != BuiltinKind::None) {
                        for (const auto& arg : e.arguments) {
                            if (!compile_expr(*arg)) return false;
                        }
                        switch (builtin) {
                            case BuiltinKind::Len:        chunk_.emit_op(OpCode::LEN, e.span); break;
                            case BuiltinKind::Push:       chunk_.emit_op(OpCode::ARRAY_PUSH, e.span); break;
                            case BuiltinKind::Pop:        chunk_.emit_op(OpCode::ARRAY_POP, e.span); break;
                            case BuiltinKind::DecFromInt: chunk_.emit_op(OpCode::INT_TO_DEC, e.span); break;
                            case BuiltinKind::DecRound:   chunk_.emit_op(OpCode::DEC_ROUND, e.span); break;
                            case BuiltinKind::DecAbs:     chunk_.emit_op(OpCode::DEC_ABS, e.span); break;
                            case BuiltinKind::DecToF64:   chunk_.emit_op(OpCode::DEC_TO_F64, e.span); break;
                            case BuiltinKind::F64ToDec:   chunk_.emit_op(OpCode::F64_TO_DEC, e.span); break;
                            case BuiltinKind::IntToF64:   chunk_.emit_op(OpCode::INT_TO_F64, e.span); break;
                            case BuiltinKind::F64ToInt:   chunk_.emit_op(OpCode::F64_TO_INT, e.span); break;
                            case BuiltinKind::F64Sqrt:    chunk_.emit_op(OpCode::F64_SQRT, e.span); break;
                            case BuiltinKind::None:       break;
                        }
                        return true;
                    }

                    const auto fn_index = checked_.function_of(e);
                    if (!fn_index.has_value()) {
                        error_ = Diagnostic{ErrorCategory::NameResolution,
                                            "internal compiler error: missing resolved function '" + e.callee + "'",
                                            std::nullopt, e.callee_span, {}};
                        return false;
                    }
                    for (const auto& arg : e.arguments) {
                        if (!compile_expr(*arg)) return false;
                    }
                    chunk_.emit_call(*fn_index, e.span);
                    return true;
                }
            },
            expr.node);
    }

    const CheckedProgram& checked_;
    Chunk& chunk_;
    bool optimize_ = true;
    std::vector<LoopContext> loops_;
    std::optional<Diagnostic> error_;
};

CompileResult fail_compile(std::vector<Diagnostic> errors) {
    CompileResult res;
    if (!errors.empty()) {
        res.error = errors.front();
        res.errors = std::move(errors);
    }
    return res;
}

std::optional<std::string> read_text_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream buf;
    buf << in.rdbuf();
    return buf.str();
}

// Recursively loads `import "rel.tavs";` files with cycle detection and diamond deduplication.
bool load_imports_recursive(const std::filesystem::path& current_file,
                            const Program& current_prog,
                            std::unordered_set<std::string>& active_stack,
                            std::unordered_set<std::string>& loaded_files,
                            std::vector<FunctionDecl>& imported_fns,
                            std::vector<std::string>& recorded_deps,
                            ParserOptions parser_opts,
                            std::vector<Diagnostic>& errors) {
    const std::filesystem::path parent_dir = current_file.parent_path();
    for (const ImportDecl& imp : current_prog.imports) {
        const std::filesystem::path target = std::filesystem::weakly_canonical(parent_dir / imp.path);
        const std::string key = target.generic_string();

        if (active_stack.contains(key)) {
            errors.push_back(Diagnostic{
                ErrorCategory::NameResolution,
                "circular import detected: '" + imp.path + "'",
                std::nullopt,
                imp.span,
                {},
            });
            return false;
        }
        if (loaded_files.contains(key)) {
            continue;
        }

        const auto text = read_text_file(target);
        if (!text.has_value()) {
            errors.push_back(Diagnostic{
                ErrorCategory::NameResolution,
                "could not open imported module '" + imp.path + "'",
                std::nullopt,
                imp.span,
                {},
            });
            return false;
        }

        const SourceFile dep_source(imp.path, *text);
        const LexResult lexed = lex(dep_source);
        if (!lexed.ok()) {
            for (const auto& d : lexed.errors) errors.push_back(d);
            return false;
        }
        ParseResult parsed = parse(lexed.tokens, parser_opts);
        if (!parsed.ok()) {
            for (const auto& d : parsed.errors) errors.push_back(d);
            return false;
        }

        active_stack.insert(key);
        if (!load_imports_recursive(target, parsed.program, active_stack, loaded_files,
                                    imported_fns, recorded_deps, parser_opts, errors)) {
            active_stack.erase(key);
            return false;
        }
        active_stack.erase(key);
        loaded_files.insert(key);
        recorded_deps.push_back(imp.path);

        // Import all functions from the dependency; only exported ones remain exported externally.
        for (FunctionDecl& fn : parsed.program.functions) {
            // Imported module functions remain callable inside the importing module;
            // mark imported functions non-exported on the importer unless re-declared.
            fn.is_exported = false;
            imported_fns.push_back(std::move(fn));
        }
    }
    return true;
}

} // namespace

CompileResult compile_ast(const Program& program,
                          const CheckedProgram& checked,
                          std::string_view source_name,
                          bool optimize,
                          std::vector<std::string> dependencies) {
    Module mod;
    mod.source_name = std::string(source_name);
    mod.entry_function = 0;
    mod.metadata.compiler_version = "3.0.0";
    mod.metadata.dec_scale = static_cast<std::uint32_t>(kDecScale);
    mod.metadata.rounding_mode = RoundingMode::HalfEven;
    mod.metadata.dependencies = std::move(dependencies);
    mod.functions.resize(checked.functions().size());

    {
        const FunctionCheckInfo& info = checked.functions()[0];
        Function& entry = mod.functions[0];
        entry.name = info.name;
        entry.param_types = info.param_types;
        entry.return_type = info.return_type;
        entry.local_types = info.local_types;
        entry.is_exported = false;
        entry.is_noalloc = false;
        entry.chunk.set_local_count(info.local_types.size());

        FunctionCompiler fc(checked, entry.chunk, optimize);
        if (!fc.compile_statements(program.statements)) {
            return fail_compile({std::move(*fc.error())});
        }
        entry.chunk.emit_op(OpCode::HALT);
    }

    for (const auto& decl : program.functions) {
        const auto fn_idx = checked.function_of(decl);
        if (!fn_idx.has_value()) {
            return fail_compile({Diagnostic{
                ErrorCategory::NameResolution,
                "internal compiler error: unresolved function '" + decl.name + "'",
                std::nullopt, decl.name_span, {},
            }});
        }
        const FunctionCheckInfo& info = checked.functions()[*fn_idx];
        Function& fn = mod.functions[*fn_idx];
        fn.name = info.name;
        fn.param_types = info.param_types;
        fn.return_type = info.return_type;
        fn.local_types = info.local_types;
        fn.is_exported = info.is_exported;
        fn.is_noalloc = info.is_noalloc;
        fn.chunk.set_local_count(info.local_types.size());

        const auto& body_block = std::get<BlockStmt>(decl.body->node);
        FunctionCompiler fc(checked, fn.chunk, optimize);
        if (!fc.compile_statements(body_block.statements)) {
            return fail_compile({std::move(*fc.error())});
        }
        if (fn.return_type.is_unit() && !definitely_returns(*decl.body)) {
            fn.chunk.emit_op(OpCode::RET_VOID, decl.span);
        }
    }

    if (optimize) {
        (void)optimize_module(mod);
    }

    return CompileResult{std::move(mod), std::nullopt, {}};
}

CheckResult check_source(const SourceFile& source, ParserOptions options) {
    LexResult lexed = lex(source);
    if (!lexed.ok()) {
        return CheckResult{std::nullopt, lexed.error, std::move(lexed.errors)};
    }
    ParseResult parsed = parse(lexed.tokens, options);
    if (!parsed.ok()) {
        return CheckResult{std::nullopt, parsed.error, std::move(parsed.errors)};
    }
    return check_program(parsed.program);
}

CompileResult compile_source(const SourceFile& source, CompileOptions options) {
    LexResult lexed = lex(source);
    if (!lexed.ok()) return fail_compile(std::move(lexed.errors));

    ParseResult parsed = parse(lexed.tokens, options.parser);
    if (!parsed.ok()) return fail_compile(std::move(parsed.errors));

    if (!parsed.program.imports.empty()) {
        return fail_compile({Diagnostic{
            ErrorCategory::NameResolution,
            "'import' declarations require compiling from a file path (compile_file)",
            std::nullopt,
            parsed.program.imports.front().span,
            {},
        }});
    }

    CheckResult checked = check_program(parsed.program);
    if (!checked.ok()) return fail_compile(std::move(checked.errors));

    return compile_ast(parsed.program, *checked.checked, source.name(), options.optimize);
}

CompileResult compile_source(const SourceFile& source, ParserOptions parser_options) {
    CompileOptions opts;
    opts.parser = parser_options;
    return compile_source(source, opts);
}

CompileResult compile_file(const std::string& file_path, CompileOptions options) {
    const std::filesystem::path entry_fs = std::filesystem::weakly_canonical(file_path);
    const auto text = read_text_file(entry_fs);
    if (!text.has_value()) {
        return fail_compile({Diagnostic{
            ErrorCategory::NameResolution,
            "could not open source file '" + file_path + "'",
            std::nullopt, std::nullopt, {},
        }});
    }

    const SourceFile source(file_path, *text);
    LexResult lexed = lex(source);
    if (!lexed.ok()) return fail_compile(std::move(lexed.errors));

    ParseResult parsed = parse(lexed.tokens, options.parser);
    if (!parsed.ok()) return fail_compile(std::move(parsed.errors));

    std::vector<FunctionDecl> imported_fns;
    std::vector<std::string> deps;
    if (!parsed.program.imports.empty()) {
        std::unordered_set<std::string> active{entry_fs.generic_string()};
        std::unordered_set<std::string> loaded;
        std::vector<Diagnostic> imp_errors;
        if (!load_imports_recursive(entry_fs, parsed.program, active, loaded,
                                    imported_fns, deps, options.parser, imp_errors)) {
            return fail_compile(std::move(imp_errors));
        }
        // Prepend imported functions before local declarations.
        std::vector<FunctionDecl> combined;
        combined.reserve(imported_fns.size() + parsed.program.functions.size());
        for (auto& fn : imported_fns) combined.push_back(std::move(fn));
        for (auto& fn : parsed.program.functions) combined.push_back(std::move(fn));
        parsed.program.functions = std::move(combined);
    }

    CheckResult checked = check_program(parsed.program);
    if (!checked.ok()) return fail_compile(std::move(checked.errors));

    return compile_ast(parsed.program, *checked.checked, file_path,
                       options.optimize, std::move(deps));
}

} // namespace tavs

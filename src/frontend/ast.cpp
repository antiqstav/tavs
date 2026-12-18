#include "frontend/ast.hpp"

#include <algorithm>
#include <sstream>

namespace tavs {

std::string_view binary_op_symbol(BinaryOp op) noexcept {
    switch (op) {
        case BinaryOp::Add:          return "+";
        case BinaryOp::Sub:          return "-";
        case BinaryOp::Mul:          return "*";
        case BinaryOp::Div:          return "/";
        case BinaryOp::Mod:          return "%";
        case BinaryOp::Equal:        return "==";
        case BinaryOp::NotEqual:     return "!=";
        case BinaryOp::Less:         return "<";
        case BinaryOp::LessEqual:    return "<=";
        case BinaryOp::Greater:      return ">";
        case BinaryOp::GreaterEqual: return ">=";
        case BinaryOp::LogicalAnd:   return "&&";
        case BinaryOp::LogicalOr:    return "||";
    }
    return "?";
}

std::string_view unary_op_symbol(UnaryOp op) noexcept {
    switch (op) {
        case UnaryOp::Negate:     return "-";
        case UnaryOp::LogicalNot: return "!";
    }
    return "?";
}

SourceSpan expr_span(const Expr& expr) noexcept {
    return std::visit([](const auto& n) noexcept { return n.span; }, expr.node);
}

SourceSpan stmt_span(const Stmt& stmt) noexcept {
    return std::visit([](const auto& n) noexcept { return n.span; }, stmt.node);
}

SourceSpan merge_spans(SourceSpan first, SourceSpan last) noexcept {
    const std::size_t start = std::min(first.offset, last.offset);
    const std::size_t end = std::max(first.offset + first.length, last.offset + last.length);
    return SourceSpan{start, end - start};
}

bool definitely_returns(const Stmt& stmt) noexcept {
    return std::visit(
        [](const auto& s) noexcept -> bool {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, ReturnStmt>) {
                return true;
            } else if constexpr (std::is_same_v<T, BlockStmt>) {
                for (const auto& inner : s.statements) {
                    if (definitely_returns(*inner)) {
                        return true;
                    }
                    if (definitely_exits_block(*inner)) {
                        return false;
                    }
                }
                return false;
            } else if constexpr (std::is_same_v<T, IfStmt>) {
                return s.else_branch != nullptr &&
                       definitely_returns(*s.then_branch) &&
                       definitely_returns(*s.else_branch);
            } else {
                return false;
            }
        },
        stmt.node);
}

bool definitely_exits_block(const Stmt& stmt) noexcept {
    return std::visit(
        [](const auto& s) noexcept -> bool {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, ReturnStmt> ||
                          std::is_same_v<T, BreakStmt> ||
                          std::is_same_v<T, ContinueStmt>) {
                return true;
            } else if constexpr (std::is_same_v<T, BlockStmt>) {
                for (const auto& inner : s.statements) {
                    if (definitely_exits_block(*inner)) {
                        return true;
                    }
                }
                return false;
            } else if constexpr (std::is_same_v<T, IfStmt>) {
                return s.else_branch != nullptr &&
                       definitely_exits_block(*s.then_branch) &&
                       definitely_exits_block(*s.else_branch);
            } else {
                return false;
            }
        },
        stmt.node);
}

std::string format_expr_sexpr(const Expr& expr) {
    return std::visit(
        [](const auto& n) -> std::string {
            using T = std::decay_t<decltype(n)>;
            if constexpr (std::is_same_v<T, IntLiteralExpr>) {
                return n.digits;
            } else if constexpr (std::is_same_v<T, DecLiteralExpr>) {
                return n.text + "d";
            } else if constexpr (std::is_same_v<T, F64LiteralExpr>) {
                return n.text;
            } else if constexpr (std::is_same_v<T, BoolLiteralExpr>) {
                return n.value ? "true" : "false";
            } else if constexpr (std::is_same_v<T, StringLiteralExpr>) {
                return "\"" + n.value + "\"";
            } else if constexpr (std::is_same_v<T, ArrayLiteralExpr>) {
                std::ostringstream out;
                out << "[";
                for (std::size_t i = 0; i < n.elements.size(); ++i) {
                    if (i > 0) out << ' ';
                    out << format_expr_sexpr(*n.elements[i]);
                }
                out << "]";
                return out.str();
            } else if constexpr (std::is_same_v<T, IndexExpr>) {
                return "(index " + format_expr_sexpr(*n.target) + " " +
                       format_expr_sexpr(*n.index) + ")";
            } else if constexpr (std::is_same_v<T, VarExpr>) {
                return n.name;
            } else if constexpr (std::is_same_v<T, GroupingExpr>) {
                return format_expr_sexpr(*n.inner);
            } else if constexpr (std::is_same_v<T, UnaryExpr>) {
                std::ostringstream out;
                out << '(' << unary_op_symbol(n.op) << ' ' << format_expr_sexpr(*n.operand) << ')';
                return out.str();
            } else if constexpr (std::is_same_v<T, BinaryExpr>) {
                std::ostringstream out;
                out << '(' << binary_op_symbol(n.op) << ' '
                    << format_expr_sexpr(*n.left) << ' '
                    << format_expr_sexpr(*n.right) << ')';
                return out.str();
            } else if constexpr (std::is_same_v<T, CallExpr>) {
                std::ostringstream out;
                out << "(call " << n.callee;
                for (const auto& arg : n.arguments) {
                    out << ' ' << format_expr_sexpr(*arg);
                }
                out << ')';
                return out.str();
            }
        },
        expr.node);
}

} // namespace tavs

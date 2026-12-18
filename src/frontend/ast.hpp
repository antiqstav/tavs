#pragma once

#include "common/source.hpp"
#include "frontend/types.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace tavs {

struct Expr;
struct Stmt;

using ExprPtr = std::unique_ptr<Expr>;
using StmtPtr = std::unique_ptr<Stmt>;

enum class UnaryOp {
    Negate,
    LogicalNot,
};

enum class BinaryOp {
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    Equal,
    NotEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    LogicalAnd,
    LogicalOr,
};

struct IntLiteralExpr {
    std::string digits;
    SourceSpan span{};
};

struct DecLiteralExpr {
    std::string text; // Digits without trailing 'd', e.g. "12.34"
    SourceSpan span{};
};

struct F64LiteralExpr {
    std::string text; // Float lexeme, e.g. "3.14" or "1e-5"
    SourceSpan span{};
};

struct BoolLiteralExpr {
    bool value = false;
    SourceSpan span{};
};

struct StringLiteralExpr {
    std::string value;
    SourceSpan span{};
};

struct ArrayLiteralExpr {
    std::vector<ExprPtr> elements;
    SourceSpan span{};
};

struct IndexExpr {
    ExprPtr target;
    ExprPtr index;
    SourceSpan span{};
};

struct VarExpr {
    std::string name;
    SourceSpan span{};
};

struct GroupingExpr {
    ExprPtr inner;
    SourceSpan span{};
};

struct UnaryExpr {
    UnaryOp op = UnaryOp::Negate;
    SourceSpan op_span{};
    ExprPtr operand;
    SourceSpan span{};
};

struct BinaryExpr {
    BinaryOp op = BinaryOp::Add;
    SourceSpan op_span{};
    ExprPtr left;
    ExprPtr right;
    SourceSpan span{};
};

struct CallExpr {
    std::string callee;
    SourceSpan callee_span{};
    std::vector<ExprPtr> arguments;
    SourceSpan span{};
};

struct Expr {
    std::variant<
        IntLiteralExpr,
        DecLiteralExpr,
        F64LiteralExpr,
        BoolLiteralExpr,
        StringLiteralExpr,
        ArrayLiteralExpr,
        IndexExpr,
        VarExpr,
        GroupingExpr,
        UnaryExpr,
        BinaryExpr,
        CallExpr> node;
};

struct LetStmt {
    std::string name;
    SourceSpan name_span{};
    std::optional<Type> declared_type;
    SourceSpan type_span{};
    ExprPtr initializer;
    SourceSpan span{};
};

struct AssignStmt {
    std::string name;
    SourceSpan name_span{};
    ExprPtr value;
    SourceSpan span{};
};

struct IndexAssignStmt {
    ExprPtr target;
    ExprPtr index;
    ExprPtr value;
    SourceSpan span{};
};

struct PrintStmt {
    ExprPtr expression;
    SourceSpan span{};
};

struct ExprStmt {
    ExprPtr expression;
    SourceSpan span{};
};

struct ReturnStmt {
    ExprPtr value; // nullptr for bare `return;`
    SourceSpan span{};
};

struct BreakStmt {
    SourceSpan span{};
};

struct ContinueStmt {
    SourceSpan span{};
};

struct BlockStmt {
    std::vector<StmtPtr> statements;
    SourceSpan span{};
};

struct IfStmt {
    ExprPtr condition;
    StmtPtr then_branch; // Always BlockStmt
    StmtPtr else_branch; // Optional BlockStmt (may be nullptr)
    SourceSpan span{};
};

struct WhileStmt {
    ExprPtr condition;
    StmtPtr body; // Always BlockStmt
    SourceSpan span{};
};

struct Stmt {
    std::variant<
        LetStmt,
        AssignStmt,
        IndexAssignStmt,
        PrintStmt,
        ExprStmt,
        ReturnStmt,
        BreakStmt,
        ContinueStmt,
        BlockStmt,
        IfStmt,
        WhileStmt> node;
};

struct ParamDecl {
    std::string name;
    SourceSpan name_span{};
    Type type = Type::Int();
    SourceSpan type_span{};
};

struct FunctionDecl {
    std::string name;
    SourceSpan name_span{};
    std::vector<ParamDecl> params;
    Type return_type = Type::Unit();
    SourceSpan return_type_span{};
    bool is_exported = false;
    bool is_noalloc = false;
    StmtPtr body; // Always BlockStmt
    SourceSpan span{};
};

struct ImportDecl {
    std::string path;
    SourceSpan span{};
};

struct Program {
    std::vector<ImportDecl> imports;
    std::vector<FunctionDecl> functions;
    std::vector<StmtPtr> statements;
};

[[nodiscard]] SourceSpan expr_span(const Expr& expr) noexcept;
[[nodiscard]] SourceSpan stmt_span(const Stmt& stmt) noexcept;
[[nodiscard]] SourceSpan merge_spans(SourceSpan first, SourceSpan last) noexcept;
[[nodiscard]] std::string_view binary_op_symbol(BinaryOp op) noexcept;
[[nodiscard]] std::string_view unary_op_symbol(UnaryOp op) noexcept;
[[nodiscard]] bool definitely_returns(const Stmt& stmt) noexcept;
[[nodiscard]] bool definitely_exits_block(const Stmt& stmt) noexcept;

[[nodiscard]] std::string format_expr_sexpr(const Expr& expr);

} // namespace tavs

#include "frontend/parser.hpp"

#include <memory>
#include <utility>

namespace tavs {

namespace {

class Parser {
public:
    Parser(const std::vector<Token>& tokens, ParserOptions options)
        : tokens_(tokens), options_(options) {}

    ParseResult parse_program() {
        ParseResult result;
        while (!check(TokenKind::Eof) && errors_.size() < options_.max_errors) {
            const std::size_t before = current_;
            if (check(TokenKind::KwImport)) {
                auto imp = parse_import_decl();
                if (imp.has_value()) {
                    result.program.imports.push_back(std::move(*imp));
                } else {
                    synchronize_top_level(before);
                }
            } else if (check(TokenKind::KwFn) || check(TokenKind::KwExport) ||
                       check(TokenKind::AttrNoAlloc)) {
                auto fn = parse_function_decl();
                if (fn.has_value()) {
                    result.program.functions.push_back(std::move(*fn));
                } else {
                    synchronize_top_level(before);
                }
            } else {
                StmtPtr stmt = parse_statement();
                if (stmt != nullptr) {
                    result.program.statements.push_back(std::move(stmt));
                } else {
                    synchronize_statement(before);
                }
            }
        }
        if (!errors_.empty()) {
            result.error = errors_.front();
            result.errors = std::move(errors_);
        }
        return result;
    }

private:
    struct DepthGuard {
        Parser& parser;
        bool entered = false;

        DepthGuard(Parser& p, SourceSpan span) : parser(p) {
            if (parser.nesting_depth_ >= parser.options_.max_nesting_depth) {
                parser.fail(span, "maximum nesting depth exceeded");
                return;
            }
            ++parser.nesting_depth_;
            entered = true;
        }

        ~DepthGuard() {
            if (entered) {
                --parser.nesting_depth_;
            }
        }
    };

    const Token& peek() const noexcept {
        if (current_ >= tokens_.size()) {
            return eof_fallback_;
        }
        return tokens_[current_];
    }

    const Token& peek_next() const noexcept {
        if (current_ + 1 >= tokens_.size()) {
            return eof_fallback_;
        }
        return tokens_[current_ + 1];
    }

    const Token& advance() noexcept {
        const Token& tok = peek();
        if (current_ < tokens_.size() && tok.kind != TokenKind::Eof) {
            ++current_;
        }
        return tok;
    }

    bool check(TokenKind kind) const noexcept {
        return peek().kind == kind;
    }

    bool check_next(TokenKind kind) const noexcept {
        return peek_next().kind == kind;
    }

    void fail(SourceSpan span, std::string message) {
        if (errors_.size() < options_.max_errors) {
            errors_.push_back(Diagnostic{
                ErrorCategory::Parse,
                std::move(message),
                std::nullopt,
                span,
                {},
            });
        }
    }

    const Token* expect(TokenKind kind, std::string message) {
        if (check(kind)) {
            return &advance();
        }
        fail(peek().span, std::move(message));
        return nullptr;
    }

    static bool is_stmt_starter(TokenKind kind) noexcept {
        switch (kind) {
            case TokenKind::KwFn:
            case TokenKind::KwExport:
            case TokenKind::KwImport:
            case TokenKind::AttrNoAlloc:
            case TokenKind::KwLet:
            case TokenKind::KwPrint:
            case TokenKind::KwReturn:
            case TokenKind::KwIf:
            case TokenKind::KwWhile:
            case TokenKind::KwBreak:
            case TokenKind::KwContinue:
                return true;
            default:
                return false;
        }
    }

    void synchronize_statement(std::size_t before) noexcept {
        if (current_ == before && !check(TokenKind::Eof)) {
            (void)advance();
        }
        while (!check(TokenKind::Eof)) {
            if (check(TokenKind::Semicolon)) {
                (void)advance();
                return;
            }
            if (check(TokenKind::RBrace) || is_stmt_starter(peek().kind)) {
                return;
            }
            (void)advance();
        }
    }

    void synchronize_top_level(std::size_t before) noexcept {
        if (current_ == before && !check(TokenKind::Eof)) {
            (void)advance();
        }
        while (!check(TokenKind::Eof)) {
            if (check(TokenKind::RBrace)) {
                (void)advance();
                return;
            }
            if (check(TokenKind::Semicolon)) {
                (void)advance();
                return;
            }
            if (is_stmt_starter(peek().kind)) {
                return;
            }
            (void)advance();
        }
    }

    std::optional<Type> parse_type_annotation(SourceSpan& out_span) {
        const Token& tok = peek();
        if (tok.kind == TokenKind::KwView) {
            const Token& vkw = advance();
            if (!expect(TokenKind::Less, "expected '<' after 'view'")) {
                return std::nullopt;
            }
            const Token& elem_tok = peek();
            BaseType elem_base = BaseType::Int;
            if (elem_tok.kind == TokenKind::KwInt) {
                (void)advance();
                elem_base = BaseType::Int;
            } else if (elem_tok.kind == TokenKind::KwDec) {
                (void)advance();
                elem_base = BaseType::Dec;
            } else if (elem_tok.kind == TokenKind::KwF64) {
                (void)advance();
                elem_base = BaseType::F64;
            } else {
                fail(elem_tok.span, "borrowed 'view<T>' only supports numeric element types 'int', 'dec', or 'f64'");
                return std::nullopt;
            }
            const Token* gt = expect(TokenKind::Greater, "expected '>' after view element type");
            if (!gt) {
                return std::nullopt;
            }
            out_span = merge_spans(vkw.span, gt->span);
            if (check(TokenKind::LBracket)) {
                fail(peek().span, "arrays of borrowed views are not supported");
                return std::nullopt;
            }
            return Type::ViewOf(elem_base);
        }

        Type t;
        if (tok.kind == TokenKind::KwInt) {
            (void)advance();
            t = Type::Int();
        } else if (tok.kind == TokenKind::KwBool) {
            (void)advance();
            t = Type::Bool();
        } else if (tok.kind == TokenKind::KwString) {
            (void)advance();
            t = Type::String();
        } else if (tok.kind == TokenKind::KwDec) {
            (void)advance();
            t = Type::Dec();
        } else if (tok.kind == TokenKind::KwF64) {
            (void)advance();
            t = Type::F64();
        } else if (tok.kind == TokenKind::KwUnit) {
            (void)advance();
            t = Type::Unit();
        } else {
            fail(tok.span, "expected type ('int', 'bool', 'string', 'dec', 'f64', 'view<T>', or 'unit'), found " +
                               std::string(token_kind_name(tok.kind)));
            return std::nullopt;
        }

        out_span = tok.span;
        while (check(TokenKind::LBracket)) {
            const Token& lb = advance();
            const Token* rb = expect(TokenKind::RBracket, "expected ']' in array type");
            if (!rb) {
                return std::nullopt;
            }
            out_span = merge_spans(out_span, rb->span);
            if (t.is_unit()) {
                fail(merge_spans(lb.span, rb->span), "arrays of 'unit' are not allowed");
                return std::nullopt;
            }
            if (t.array_depth >= Type::kMaxArrayDepth) {
                fail(out_span, "array type nesting exceeds maximum depth");
                return std::nullopt;
            }
            t = Type::ArrayOf(t);
        }
        return t;
    }

    // import_decl := "import" STRING ";"
    std::optional<ImportDecl> parse_import_decl() {
        const Token& kw = advance();
        const Token* path = expect(TokenKind::StringLiteral, "expected string file path after 'import'");
        if (!path) {
            return std::nullopt;
        }
        const Token* semi = expect(TokenKind::Semicolon, "expected ';' after import declaration");
        if (!semi) {
            return std::nullopt;
        }
        return ImportDecl{path->lexeme, merge_spans(kw.span, semi->span)};
    }

    // function_decl := ("export" | "@noalloc")* "fn" IDENT "(" parameters? ")" "->" return_type block
    std::optional<FunctionDecl> parse_function_decl() {
        const SourceSpan start_span = peek().span;
        bool is_exported = false;
        bool is_noalloc = false;
        while (check(TokenKind::KwExport) || check(TokenKind::AttrNoAlloc)) {
            if (check(TokenKind::KwExport)) {
                (void)advance();
                is_exported = true;
            } else {
                (void)advance();
                is_noalloc = true;
            }
        }

        const Token* fn_kw = expect(TokenKind::KwFn, "expected 'fn' after function modifiers");
        if (!fn_kw) {
            return std::nullopt;
        }
        const Token* name = expect(TokenKind::Identifier, "expected function name after 'fn'");
        if (!name) {
            return std::nullopt;
        }
        if (!expect(TokenKind::LParen, "expected '(' after function name")) {
            return std::nullopt;
        }

        std::vector<ParamDecl> params;
        if (!check(TokenKind::RParen)) {
            while (true) {
                const Token* param_name =
                    expect(TokenKind::Identifier, "expected parameter name");
                if (!param_name) {
                    return std::nullopt;
                }
                if (!expect(TokenKind::Colon, "expected ':' after parameter name")) {
                    return std::nullopt;
                }
                SourceSpan type_span{};
                const auto param_type = parse_type_annotation(type_span);
                if (!param_type.has_value()) {
                    return std::nullopt;
                }
                params.push_back(ParamDecl{
                    param_name->lexeme,
                    param_name->span,
                    *param_type,
                    type_span,
                });
                if (!check(TokenKind::Comma)) {
                    break;
                }
                (void)advance();
            }
        }

        if (!expect(TokenKind::RParen, "expected ')' after parameter list")) {
            return std::nullopt;
        }
        if (!expect(TokenKind::Arrow, "expected '->' and return type in function declaration")) {
            return std::nullopt;
        }

        SourceSpan ret_span{};
        const auto ret_type = parse_type_annotation(ret_span);
        if (!ret_type.has_value()) {
            return std::nullopt;
        }

        if (!check(TokenKind::LBrace)) {
            fail(peek().span, "expected '{' to start function body");
            return std::nullopt;
        }
        StmtPtr body = parse_block_stmt();
        if (!body) {
            return std::nullopt;
        }

        const SourceSpan full_span = merge_spans(start_span, stmt_span(*body));
        return FunctionDecl{
            name->lexeme,
            name->span,
            std::move(params),
            *ret_type,
            ret_span,
            is_exported,
            is_noalloc,
            std::move(body),
            full_span,
        };
    }

    StmtPtr parse_statement() {
        if (check(TokenKind::KwFn) || check(TokenKind::KwExport) ||
            check(TokenKind::AttrNoAlloc) || check(TokenKind::KwImport)) {
            fail(peek().span, "function and import declarations are only allowed at file scope");
            return nullptr;
        }
        if (check(TokenKind::KwLet)) {
            return parse_let_stmt();
        }
        if (check(TokenKind::KwPrint)) {
            return parse_print_stmt();
        }
        if (check(TokenKind::KwReturn)) {
            return parse_return_stmt();
        }
        if (check(TokenKind::KwBreak)) {
            return parse_break_stmt();
        }
        if (check(TokenKind::KwContinue)) {
            return parse_continue_stmt();
        }
        if (check(TokenKind::KwIf)) {
            return parse_if_stmt();
        }
        if (check(TokenKind::KwWhile)) {
            return parse_while_stmt();
        }
        if (check(TokenKind::LBrace)) {
            return parse_block_stmt();
        }
        return parse_assign_or_expr_stmt();
    }

    // let_stmt := "let" IDENT (":" type)? "=" expression ";"
    StmtPtr parse_let_stmt() {
        const Token& kw = advance();
        const Token* name = expect(TokenKind::Identifier, "expected variable name after 'let'");
        if (!name) {
            return nullptr;
        }

        std::optional<Type> declared_type;
        SourceSpan type_span{};
        if (check(TokenKind::Colon)) {
            (void)advance();
            declared_type = parse_type_annotation(type_span);
            if (!declared_type.has_value()) {
                return nullptr;
            }
        }

        if (!expect(TokenKind::Equal, "expected '=' and initializer in variable declaration")) {
            return nullptr;
        }
        ExprPtr init = parse_expression();
        if (!init) {
            return nullptr;
        }
        const Token* semi = expect(TokenKind::Semicolon, "expected ';' after variable declaration");
        if (!semi) {
            return nullptr;
        }
        return std::make_unique<Stmt>(Stmt{
            LetStmt{name->lexeme, name->span, declared_type, type_span,
                    std::move(init), merge_spans(kw.span, semi->span)},
        });
    }

    // Handles `name = expr;`, `arr[i] = expr;`, and `expr;`.
    StmtPtr parse_assign_or_expr_stmt() {
        ExprPtr lhs = parse_expression();
        if (!lhs) {
            return nullptr;
        }
        const SourceSpan start = expr_span(*lhs);

        if (check(TokenKind::Equal)) {
            (void)advance(); // '='
            ExprPtr value = parse_expression();
            if (!value) {
                return nullptr;
            }
            const Token* semi = expect(TokenKind::Semicolon, "expected ';' after assignment");
            if (!semi) {
                return nullptr;
            }
            const SourceSpan full = merge_spans(start, semi->span);

            if (auto* var = std::get_if<VarExpr>(&lhs->node)) {
                return std::make_unique<Stmt>(Stmt{
                    AssignStmt{std::move(var->name), var->span, std::move(value), full},
                });
            }
            if (auto* idx = std::get_if<IndexExpr>(&lhs->node)) {
                return std::make_unique<Stmt>(Stmt{
                    IndexAssignStmt{std::move(idx->target), std::move(idx->index),
                                    std::move(value), full},
                });
            }

            fail(start, "invalid assignment target (must be a variable or array element)");
            return nullptr;
        }

        const Token* semi = expect(TokenKind::Semicolon, "expected ';' after expression");
        if (!semi) {
            return nullptr;
        }
        return std::make_unique<Stmt>(Stmt{
            ExprStmt{std::move(lhs), merge_spans(start, semi->span)},
        });
    }

    StmtPtr parse_print_stmt() {
        const Token& kw = advance();
        if (!expect(TokenKind::LParen, "expected '(' after 'print'")) {
            return nullptr;
        }
        ExprPtr expr = parse_expression();
        if (!expr) {
            return nullptr;
        }
        if (!expect(TokenKind::RParen, "expected ')' after print argument")) {
            return nullptr;
        }
        const Token* semi = expect(TokenKind::Semicolon, "expected ';' after print statement");
        if (!semi) {
            return nullptr;
        }
        return std::make_unique<Stmt>(Stmt{
            PrintStmt{std::move(expr), merge_spans(kw.span, semi->span)},
        });
    }

    StmtPtr parse_return_stmt() {
        const Token& kw = advance();
        ExprPtr value = nullptr;
        if (!check(TokenKind::Semicolon)) {
            value = parse_expression();
            if (!value) {
                return nullptr;
            }
        }
        const Token* semi = expect(TokenKind::Semicolon, "expected ';' after return statement");
        if (!semi) {
            return nullptr;
        }
        return std::make_unique<Stmt>(Stmt{
            ReturnStmt{std::move(value), merge_spans(kw.span, semi->span)},
        });
    }

    StmtPtr parse_break_stmt() {
        const Token& kw = advance();
        const Token* semi = expect(TokenKind::Semicolon, "expected ';' after 'break'");
        if (!semi) {
            return nullptr;
        }
        return std::make_unique<Stmt>(Stmt{
            BreakStmt{merge_spans(kw.span, semi->span)},
        });
    }

    StmtPtr parse_continue_stmt() {
        const Token& kw = advance();
        const Token* semi = expect(TokenKind::Semicolon, "expected ';' after 'continue'");
        if (!semi) {
            return nullptr;
        }
        return std::make_unique<Stmt>(Stmt{
            ContinueStmt{merge_spans(kw.span, semi->span)},
        });
    }

    StmtPtr parse_if_stmt() {
        const Token& kw = advance();
        ExprPtr cond = parse_expression();
        if (!cond) {
            return nullptr;
        }
        if (!check(TokenKind::LBrace)) {
            fail(peek().span, "expected '{' after if condition");
            return nullptr;
        }
        StmtPtr then_branch = parse_block_stmt();
        if (!then_branch) {
            return nullptr;
        }
        SourceSpan end_span = stmt_span(*then_branch);

        StmtPtr else_branch = nullptr;
        if (check(TokenKind::KwElse)) {
            (void)advance();
            if (!check(TokenKind::LBrace)) {
                fail(peek().span, "expected '{' after 'else'");
                return nullptr;
            }
            else_branch = parse_block_stmt();
            if (!else_branch) {
                return nullptr;
            }
            end_span = stmt_span(*else_branch);
        }

        return std::make_unique<Stmt>(Stmt{
            IfStmt{std::move(cond), std::move(then_branch), std::move(else_branch),
                   merge_spans(kw.span, end_span)},
        });
    }

    StmtPtr parse_while_stmt() {
        const Token& kw = advance();
        ExprPtr cond = parse_expression();
        if (!cond) {
            return nullptr;
        }
        if (!check(TokenKind::LBrace)) {
            fail(peek().span, "expected '{' after while condition");
            return nullptr;
        }
        StmtPtr body = parse_block_stmt();
        if (!body) {
            return nullptr;
        }
        const SourceSpan end_span = stmt_span(*body);
        return std::make_unique<Stmt>(Stmt{
            WhileStmt{std::move(cond), std::move(body), merge_spans(kw.span, end_span)},
        });
    }

    StmtPtr parse_block_stmt() {
        const Token& lbrace = advance();
        DepthGuard guard(*this, lbrace.span);
        if (!guard.entered) {
            return nullptr;
        }

        std::vector<StmtPtr> stmts;
        while (!check(TokenKind::RBrace) && !check(TokenKind::Eof) &&
               errors_.size() < options_.max_errors) {
            const std::size_t before = current_;
            StmtPtr stmt = parse_statement();
            if (stmt != nullptr) {
                stmts.push_back(std::move(stmt));
            } else {
                synchronize_statement(before);
            }
        }

        const Token* rbrace = expect(TokenKind::RBrace, "expected '}' to close block");
        if (!rbrace) {
            return nullptr;
        }
        return std::make_unique<Stmt>(Stmt{
            BlockStmt{std::move(stmts), merge_spans(lbrace.span, rbrace->span)},
        });
    }

    ExprPtr parse_expression() { return parse_logical_or(); }

    ExprPtr parse_logical_or() {
        ExprPtr left = parse_logical_and();
        if (!left) return nullptr;

        while (check(TokenKind::PipePipe)) {
            const Token& op_tok = advance();
            ExprPtr right = parse_logical_and();
            if (!right) return nullptr;
            const SourceSpan full = merge_spans(expr_span(*left), expr_span(*right));
            left = std::make_unique<Expr>(Expr{
                BinaryExpr{BinaryOp::LogicalOr, op_tok.span, std::move(left), std::move(right), full},
            });
        }
        return left;
    }

    ExprPtr parse_logical_and() {
        ExprPtr left = parse_equality();
        if (!left) return nullptr;

        while (check(TokenKind::AmpAmp)) {
            const Token& op_tok = advance();
            ExprPtr right = parse_equality();
            if (!right) return nullptr;
            const SourceSpan full = merge_spans(expr_span(*left), expr_span(*right));
            left = std::make_unique<Expr>(Expr{
                BinaryExpr{BinaryOp::LogicalAnd, op_tok.span, std::move(left), std::move(right), full},
            });
        }
        return left;
    }

    ExprPtr parse_equality() {
        ExprPtr left = parse_comparison();
        if (!left) return nullptr;

        while (check(TokenKind::EqualEqual) || check(TokenKind::BangEqual)) {
            const Token& op_tok = advance();
            const BinaryOp op =
                (op_tok.kind == TokenKind::EqualEqual) ? BinaryOp::Equal : BinaryOp::NotEqual;
            ExprPtr right = parse_comparison();
            if (!right) return nullptr;
            const SourceSpan full = merge_spans(expr_span(*left), expr_span(*right));
            left = std::make_unique<Expr>(Expr{
                BinaryExpr{op, op_tok.span, std::move(left), std::move(right), full},
            });
        }
        return left;
    }

    ExprPtr parse_comparison() {
        ExprPtr left = parse_addition();
        if (!left) return nullptr;

        while (check(TokenKind::Less) || check(TokenKind::LessEqual) ||
               check(TokenKind::Greater) || check(TokenKind::GreaterEqual)) {
            const Token& op_tok = advance();
            BinaryOp op = BinaryOp::Less;
            switch (op_tok.kind) {
                case TokenKind::Less:         op = BinaryOp::Less; break;
                case TokenKind::LessEqual:    op = BinaryOp::LessEqual; break;
                case TokenKind::Greater:      op = BinaryOp::Greater; break;
                case TokenKind::GreaterEqual: op = BinaryOp::GreaterEqual; break;
                default: break;
            }
            ExprPtr right = parse_addition();
            if (!right) return nullptr;
            const SourceSpan full = merge_spans(expr_span(*left), expr_span(*right));
            left = std::make_unique<Expr>(Expr{
                BinaryExpr{op, op_tok.span, std::move(left), std::move(right), full},
            });
        }
        return left;
    }

    ExprPtr parse_addition() {
        ExprPtr left = parse_multiplication();
        if (!left) return nullptr;

        while (check(TokenKind::Plus) || check(TokenKind::Minus)) {
            const Token& op_tok = advance();
            const BinaryOp op = (op_tok.kind == TokenKind::Plus) ? BinaryOp::Add : BinaryOp::Sub;
            ExprPtr right = parse_multiplication();
            if (!right) return nullptr;
            const SourceSpan full = merge_spans(expr_span(*left), expr_span(*right));
            left = std::make_unique<Expr>(Expr{
                BinaryExpr{op, op_tok.span, std::move(left), std::move(right), full},
            });
        }
        return left;
    }

    ExprPtr parse_multiplication() {
        ExprPtr left = parse_unary();
        if (!left) return nullptr;

        while (check(TokenKind::Star) || check(TokenKind::Slash) || check(TokenKind::Percent)) {
            const Token& op_tok = advance();
            BinaryOp op = BinaryOp::Mul;
            if (op_tok.kind == TokenKind::Slash) {
                op = BinaryOp::Div;
            } else if (op_tok.kind == TokenKind::Percent) {
                op = BinaryOp::Mod;
            }
            ExprPtr right = parse_unary();
            if (!right) return nullptr;
            const SourceSpan full = merge_spans(expr_span(*left), expr_span(*right));
            left = std::make_unique<Expr>(Expr{
                BinaryExpr{op, op_tok.span, std::move(left), std::move(right), full},
            });
        }
        return left;
    }

    ExprPtr parse_unary() {
        if (check(TokenKind::Minus) || check(TokenKind::Bang)) {
            const Token& op_tok = advance();
            const UnaryOp op =
                (op_tok.kind == TokenKind::Minus) ? UnaryOp::Negate : UnaryOp::LogicalNot;
            DepthGuard guard(*this, op_tok.span);
            if (!guard.entered) return nullptr;
            ExprPtr operand = parse_unary();
            if (!operand) return nullptr;
            const SourceSpan full = merge_spans(op_tok.span, expr_span(*operand));
            return std::make_unique<Expr>(Expr{
                UnaryExpr{op, op_tok.span, std::move(operand), full},
            });
        }
        return parse_postfix();
    }

    // Postfix indexing: primary ("[" expression "]")*
    ExprPtr parse_postfix() {
        ExprPtr expr = parse_call_or_primary();
        if (!expr) return nullptr;

        while (check(TokenKind::LBracket)) {
            const Token& lbrack = advance();
            DepthGuard guard(*this, lbrack.span);
            if (!guard.entered) return nullptr;
            ExprPtr idx = parse_expression();
            if (!idx) return nullptr;
            const Token* rbrack = expect(TokenKind::RBracket, "expected ']' after index expression");
            if (!rbrack) return nullptr;
            const SourceSpan full = merge_spans(expr_span(*expr), rbrack->span);
            expr = std::make_unique<Expr>(Expr{
                IndexExpr{std::move(expr), std::move(idx), full},
            });
        }
        return expr;
    }

    ExprPtr parse_call_or_primary() {
        if (check(TokenKind::Identifier) && check_next(TokenKind::LParen)) {
            const Token& name = advance();
            const Token& lparen = advance();
            DepthGuard guard(*this, lparen.span);
            if (!guard.entered) return nullptr;

            std::vector<ExprPtr> args;
            if (!check(TokenKind::RParen)) {
                while (true) {
                    ExprPtr arg = parse_expression();
                    if (!arg) return nullptr;
                    args.push_back(std::move(arg));
                    if (!check(TokenKind::Comma)) break;
                    (void)advance();
                }
            }
            const Token* rparen = expect(TokenKind::RParen, "expected ')' after function arguments");
            if (!rparen) return nullptr;
            return std::make_unique<Expr>(Expr{
                CallExpr{name.lexeme, name.span, std::move(args),
                         merge_spans(name.span, rparen->span)},
            });
        }

        if (check(TokenKind::Integer)) {
            const Token& tok = advance();
            return std::make_unique<Expr>(Expr{IntLiteralExpr{tok.lexeme, tok.span}});
        }

        if (check(TokenKind::DecimalLiteral)) {
            const Token& tok = advance();
            return std::make_unique<Expr>(Expr{DecLiteralExpr{tok.lexeme, tok.span}});
        }

        if (check(TokenKind::FloatLiteral)) {
            const Token& tok = advance();
            return std::make_unique<Expr>(Expr{F64LiteralExpr{tok.lexeme, tok.span}});
        }

        if (check(TokenKind::StringLiteral)) {
            const Token& tok = advance();
            return std::make_unique<Expr>(Expr{StringLiteralExpr{tok.lexeme, tok.span}});
        }

        if (check(TokenKind::KwTrue) || check(TokenKind::KwFalse)) {
            const Token& tok = advance();
            return std::make_unique<Expr>(Expr{
                BoolLiteralExpr{tok.kind == TokenKind::KwTrue, tok.span},
            });
        }

        if (check(TokenKind::Identifier)) {
            const Token& tok = advance();
            return std::make_unique<Expr>(Expr{VarExpr{tok.lexeme, tok.span}});
        }

        if (check(TokenKind::LBracket)) {
            const Token& lbrack = advance();
            DepthGuard guard(*this, lbrack.span);
            if (!guard.entered) return nullptr;

            std::vector<ExprPtr> elems;
            if (!check(TokenKind::RBracket)) {
                while (true) {
                    ExprPtr elem = parse_expression();
                    if (!elem) return nullptr;
                    elems.push_back(std::move(elem));
                    if (!check(TokenKind::Comma)) break;
                    (void)advance();
                }
            }
            const Token* rbrack = expect(TokenKind::RBracket, "expected ']' after array elements");
            if (!rbrack) return nullptr;
            return std::make_unique<Expr>(Expr{
                ArrayLiteralExpr{std::move(elems), merge_spans(lbrack.span, rbrack->span)},
            });
        }

        if (check(TokenKind::LParen)) {
            const Token& lparen = advance();
            DepthGuard guard(*this, lparen.span);
            if (!guard.entered) return nullptr;
            ExprPtr inner = parse_expression();
            if (!inner) return nullptr;
            const Token* rparen = expect(TokenKind::RParen, "expected ')' after expression");
            if (!rparen) return nullptr;
            return std::make_unique<Expr>(Expr{
                GroupingExpr{std::move(inner), merge_spans(lparen.span, rparen->span)},
            });
        }

        const Token& bad = peek();
        fail(bad.span, "expected expression, found " + std::string(token_kind_name(bad.kind)));
        return nullptr;
    }

    const std::vector<Token>& tokens_;
    ParserOptions options_;
    std::size_t current_ = 0;
    std::size_t nesting_depth_ = 0;
    std::vector<Diagnostic> errors_;
    Token eof_fallback_{TokenKind::Eof, "", SourceSpan{0, 0}};
};

} // namespace

ParseResult parse(const std::vector<Token>& tokens, ParserOptions options) {
    Parser parser(tokens, options);
    return parser.parse_program();
}

} // namespace tavs

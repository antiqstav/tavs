#include "common/diagnostic.hpp"
#include "common/source.hpp"
#include "frontend/ast.hpp"
#include "frontend/checker.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "test_harness.hpp"

#include <string>

namespace {

tavs::ParseResult parse_ok(const std::string& code) {
    const tavs::SourceFile source("check.tavs", code);
    const tavs::LexResult lexed = tavs::lex(source);
    TAVS_EXPECT_TRUE(lexed.ok());
    tavs::ParseResult parsed = tavs::parse(lexed.tokens);
    TAVS_EXPECT_TRUE(parsed.ok());
    return parsed;
}

void expect_check_error(const std::string& code,
                        tavs::ErrorCategory expected_cat,
                        const std::string& msg_substr) {
    const tavs::ParseResult parsed = parse_ok(code);
    const tavs::CheckResult res = tavs::check_program(parsed.program);
    TAVS_EXPECT_TRUE(!res.ok());
    TAVS_EXPECT_TRUE(res.error.has_value());
    TAVS_EXPECT_TRUE(res.error->category == expected_cat);
    TAVS_EXPECT_TRUE(res.error->message.find(msg_substr) != std::string::npos);
}

void test_inner_shadowing_assigns_distinct_slots() {
    const tavs::ParseResult parsed = parse_ok(
        "let x = 4;\n"
        "{\n"
        "    let x = x + 1;\n"
        "    print(x);\n"
        "}\n"
        "print(x);\n");

    const tavs::CheckResult checked = tavs::check_program(parsed.program);
    TAVS_EXPECT_TRUE(checked.ok());
    TAVS_EXPECT_EQ(checked.checked->local_count(), std::size_t{2});

    // Outer let x -> slot 0
    const auto& outer_let = std::get<tavs::LetStmt>(parsed.program.statements[0]->node);
    TAVS_EXPECT_EQ(checked.checked->slot_of(outer_let).value_or(99), std::uint16_t{0});

    // Inner block: `let x = x + 1;` -> initializer reads outer slot 0, binds inner slot 1
    const auto& block = std::get<tavs::BlockStmt>(parsed.program.statements[1]->node);
    const auto& inner_let = std::get<tavs::LetStmt>(block.statements[0]->node);
    TAVS_EXPECT_EQ(checked.checked->slot_of(inner_let).value_or(99), std::uint16_t{1});

    const auto& init_add = std::get<tavs::BinaryExpr>(inner_let.initializer->node);
    const auto& init_var = std::get<tavs::VarExpr>(init_add.left->node);
    TAVS_EXPECT_EQ(checked.checked->slot_of(init_var).value_or(99), std::uint16_t{0});

    // Inner print(x) -> reads inner slot 1
    const auto& inner_print = std::get<tavs::PrintStmt>(block.statements[1]->node);
    const auto& inner_ref = std::get<tavs::VarExpr>(inner_print.expression->node);
    TAVS_EXPECT_EQ(checked.checked->slot_of(inner_ref).value_or(99), std::uint16_t{1});

    // Outer print(x) -> reads outer slot 0 again
    const auto& outer_print = std::get<tavs::PrintStmt>(parsed.program.statements[2]->node);
    const auto& outer_ref = std::get<tavs::VarExpr>(outer_print.expression->node);
    TAVS_EXPECT_EQ(checked.checked->slot_of(outer_ref).value_or(99), std::uint16_t{0});
}

void test_outer_assignment_from_inner_block_resolves_to_outer_slot() {
    const tavs::ParseResult parsed = parse_ok(
        "let x = 1;\n"
        "{\n"
        "    x = x + 5;\n"
        "}\n");

    const tavs::CheckResult checked = tavs::check_program(parsed.program);
    TAVS_EXPECT_TRUE(checked.ok());
    TAVS_EXPECT_EQ(checked.checked->local_count(), std::size_t{1});

    const auto& block = std::get<tavs::BlockStmt>(parsed.program.statements[1]->node);
    const auto& assign = std::get<tavs::AssignStmt>(block.statements[0]->node);
    TAVS_EXPECT_EQ(checked.checked->slot_of(assign).value_or(99), std::uint16_t{0});
}

void test_name_resolution_errors() {
    // Self-reference in initializer with no outer x
    expect_check_error("let x = x + 1;", tavs::ErrorCategory::NameResolution, "undefined variable 'x'");

    // Duplicate declaration in same top-level scope
    expect_check_error(
        "let x = 1; let x = 2;",
        tavs::ErrorCategory::NameResolution,
        "already declared");

    // Duplicate declaration in same block scope
    expect_check_error(
        "{ let a = true; let a = false; }",
        tavs::ErrorCategory::NameResolution,
        "already declared");

    // Use after inner scope ends
    expect_check_error(
        "{ let y = 10; } print(y);",
        tavs::ErrorCategory::NameResolution,
        "undefined variable 'y'");

    // Assignment to missing variable
    expect_check_error(
        "z = 5;",
        tavs::ErrorCategory::NameResolution,
        "undefined variable 'z'");

    // Use before declaration
    expect_check_error(
        "print(a); let a = 1;",
        tavs::ErrorCategory::NameResolution,
        "undefined variable 'a'");
}

void test_static_type_checking_rules() {
    // Valid scalar combinations
    {
        const tavs::ParseResult parsed = parse_ok(
            "let n = 10;\n"
            "let b = (n + 5) >= 15;\n"
            "let eq1 = n == 10;\n"
            "let eq2 = b != false;\n"
            "print(eq1 == eq2);\n");
        const tavs::CheckResult checked = tavs::check_program(parsed.program);
        TAVS_EXPECT_TRUE(checked.ok());
        TAVS_EXPECT_EQ(checked.checked->local_count(), std::size_t{4});
        TAVS_EXPECT_TRUE(checked.checked->local_types()[0] == tavs::Type::Int());
        TAVS_EXPECT_TRUE(checked.checked->local_types()[1] == tavs::Type::Bool());
        TAVS_EXPECT_TRUE(checked.checked->local_types()[2] == tavs::Type::Bool());
        TAVS_EXPECT_TRUE(checked.checked->local_types()[3] == tavs::Type::Bool());
    }

    // Wrong types on arithmetic, negation, ordering, equality, and assignment
    expect_check_error("print(true + 1);", tavs::ErrorCategory::Type, "'+' requires matching int, dec, f64, or string");
    expect_check_error("print(1 - false);", tavs::ErrorCategory::Type, "'-' requires two int");
    expect_check_error("print(-true);", tavs::ErrorCategory::Type, "unary '-' requires an int");
    expect_check_error("print(true < false);", tavs::ErrorCategory::Type, "'<' requires two int");
    expect_check_error("print(1 <= true);", tavs::ErrorCategory::Type, "'<=' requires two int");
    expect_check_error("print(1 == true);", tavs::ErrorCategory::Type, "same value type");
    expect_check_error("print(false != 0);", tavs::ErrorCategory::Type, "same value type");
    expect_check_error(
        "let x = 1; x = true;",
        tavs::ErrorCategory::Type,
        "cannot assign value of type bool to variable 'x' of type int");
    expect_check_error(
        "let flag = true; flag = 0;",
        tavs::ErrorCategory::Type,
        "cannot assign value of type int to variable 'flag' of type bool");
}

void test_m4_control_flow_and_logic_types() {
    expect_check_error("if 1 { print(1); }", tavs::ErrorCategory::Type, "'if' condition must have type bool");
    expect_check_error("while 42 { print(1); }", tavs::ErrorCategory::Type, "'while' condition must have type bool");
    expect_check_error("print(!1);", tavs::ErrorCategory::Type, "unary '!' requires a bool");
    expect_check_error("print(1 && true);", tavs::ErrorCategory::Type, "'&&' requires two bool");
    expect_check_error("print(false || 0);", tavs::ErrorCategory::Type, "'||' requires two bool");
}

void test_m5_function_signatures_returns_and_unit_rules() {
    // Missing return on one path
    expect_check_error(
        "fn f(x: int) -> int { if x > 0 { return 1; } }",
        tavs::ErrorCategory::Type,
        "may exit without returning");

    // Wrong return type
    expect_check_error(
        "fn f() -> int { return true; }",
        tavs::ErrorCategory::Type,
        "return type mismatch");

    // Returning value from unit function
    expect_check_error(
        "fn f() -> unit { return 1; }",
        tavs::ErrorCategory::Type,
        "unit function");

    // Bare return in int function
    expect_check_error(
        "fn f() -> int { return; }",
        tavs::ErrorCategory::Type,
        "must return a value");

    // Top-level return rejected
    expect_check_error(
        "return 1;",
        tavs::ErrorCategory::Type,
        "not allowed at top level");

    // Duplicate function name
    expect_check_error(
        "fn f() -> unit {} fn f() -> unit {}",
        tavs::ErrorCategory::NameResolution,
        "duplicate function");

    // Duplicate parameter name
    expect_check_error(
        "fn f(x: int, x: int) -> int { return x; }",
        tavs::ErrorCategory::NameResolution,
        "duplicate parameter");

    // Parameter shadowing in outer function body scope rejected (Section 4.5)
    expect_check_error(
        "fn f(x: int) -> int { let x = 2; return x; }",
        tavs::ErrorCategory::NameResolution,
        "already declared");

    // Unit parameter rejected
    expect_check_error(
        "fn f(x: unit) -> unit {}",
        tavs::ErrorCategory::Type,
        "cannot have type unit");

    // Wrong arity & argument types
    expect_check_error(
        "fn add(a: int, b: int) -> int { return a + b; } print(add(1));",
        tavs::ErrorCategory::Type,
        "expects 2 argument");
    expect_check_error(
        "fn add(a: int, b: int) -> int { return a + b; } print(add(1, true));",
        tavs::ErrorCategory::Type,
        "argument 2 of 'add'");

    // Unknown function
    expect_check_error(
        "print(nope(1));",
        tavs::ErrorCategory::NameResolution,
        "unknown function 'nope'");

    // Unit call cannot be used as a value
    expect_check_error(
        "fn log(x: int) -> unit { print(x); } let v = log(1);",
        tavs::ErrorCategory::Type,
        "type unit");
    expect_check_error(
        "fn log(x: int) -> unit { print(x); } print(log(1));",
        tavs::ErrorCategory::Type,
        "found unit");

    // Top-level variable cannot be accessed from inside a function
    expect_check_error(
        "let g = 5; fn f() -> int { return g; }",
        tavs::ErrorCategory::NameResolution,
        "undefined variable 'g'");
}

} // namespace

int main() {
    tavs::test::TestRunner runner;
    runner.add("inner_shadowing_assigns_distinct_slots",
               test_inner_shadowing_assigns_distinct_slots);
    runner.add("outer_assignment_from_inner_block_resolves_to_outer_slot",
               test_outer_assignment_from_inner_block_resolves_to_outer_slot);
    runner.add("name_resolution_errors", test_name_resolution_errors);
    runner.add("static_type_checking_rules", test_static_type_checking_rules);
    runner.add("m4_control_flow_and_logic_types", test_m4_control_flow_and_logic_types);
    runner.add("m5_function_signatures_returns_and_unit_rules",
               test_m5_function_signatures_returns_and_unit_rules);
    return runner.run_all();
}

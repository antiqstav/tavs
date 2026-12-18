#include "bytecode/disassembler.hpp"
#include "common/diagnostic.hpp"
#include "common/source.hpp"
#include "frontend/ast.hpp"
#include "frontend/compiler.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "test_harness.hpp"
#include "vm/vm.hpp"

#include <string>

namespace {

std::string run_tavs_ok(const std::string& code) {
    const tavs::SourceFile source("test.tavs", code);
    const tavs::CompileResult compiled = tavs::compile_source(source);
    TAVS_EXPECT_TRUE(compiled.ok());

    tavs::VM vm;
    tavs::test::OutputCapture out;
    const tavs::Status status = vm.run(*compiled.module, out.stream());
    TAVS_EXPECT_TRUE(status.ok());
    return out.str();
}

std::string parse_single_expr_sexpr(const std::string& expr_src) {
    const tavs::SourceFile source("expr.tavs", "print(" + expr_src + ");");
    const tavs::LexResult lexed = tavs::lex(source);
    TAVS_EXPECT_TRUE(lexed.ok());
    const tavs::ParseResult parsed = tavs::parse(lexed.tokens);
    TAVS_EXPECT_TRUE(parsed.ok());
    TAVS_EXPECT_EQ(parsed.program.statements.size(), std::size_t{1});

    const auto* print_stmt = std::get_if<tavs::PrintStmt>(&parsed.program.statements[0]->node);
    TAVS_EXPECT_TRUE(print_stmt != nullptr);
    return tavs::format_expr_sexpr(*print_stmt->expression);
}

void test_empty_and_comment_only_sources() {
    TAVS_EXPECT_EQ(run_tavs_ok(""), std::string(""));
    TAVS_EXPECT_EQ(run_tavs_ok("   \t\r\n  "), std::string(""));
    TAVS_EXPECT_EQ(run_tavs_ok("// only a comment\n// second line"), std::string(""));
}

void test_lexer_spans_and_bad_characters() {
    const tavs::SourceFile source("bad.tavs", "print(1);\n  @\n");
    const tavs::LexResult lexed = tavs::lex(source);
    TAVS_EXPECT_TRUE(!lexed.ok());
    TAVS_EXPECT_TRUE(lexed.error.has_value());
    TAVS_EXPECT_TRUE(lexed.error->category == tavs::ErrorCategory::Lexical);
    TAVS_EXPECT_TRUE(lexed.error->span.has_value());

    const tavs::SourceLocation loc = source.location_of(lexed.error->span->offset);
    TAVS_EXPECT_EQ(loc.line, std::size_t{2});
    TAVS_EXPECT_EQ(loc.column, std::size_t{3});

    const std::string rendered = tavs::format_diagnostic(*lexed.error, source);
    TAVS_EXPECT_TRUE(rendered.find("bad.tavs:2:3: lexical error:") != std::string::npos);
    TAVS_EXPECT_TRUE(rendered.find("  @") != std::string::npos);
}

void test_ast_precedence_and_associativity() {
    TAVS_EXPECT_EQ(parse_single_expr_sexpr("2 + 3 * 4"), std::string("(+ 2 (* 3 4))"));
    TAVS_EXPECT_EQ(parse_single_expr_sexpr("(2 + 3) * 4"), std::string("(* (+ 2 3) 4)"));
    TAVS_EXPECT_EQ(parse_single_expr_sexpr("8 - 3 - 1"), std::string("(- (- 8 3) 1)"));
    TAVS_EXPECT_EQ(parse_single_expr_sexpr("24 / 6 / 2"), std::string("(/ (/ 24 6) 2)"));
    TAVS_EXPECT_EQ(parse_single_expr_sexpr("-2 * 3"), std::string("(* (- 2) 3)"));
    TAVS_EXPECT_EQ(parse_single_expr_sexpr("--5"), std::string("(- (- 5))"));
    TAVS_EXPECT_EQ(parse_single_expr_sexpr("10 - -3"), std::string("(- 10 (- 3))"));
}

void test_m2_acceptance_programs() {
    TAVS_EXPECT_EQ(run_tavs_ok("print(2 + 3 * 4);"), std::string("14\n"));
    TAVS_EXPECT_EQ(run_tavs_ok("print((2 + 3) * 4);"), std::string("20\n"));
    TAVS_EXPECT_EQ(run_tavs_ok("print(8 - 3 - 1);"), std::string("4\n"));
    TAVS_EXPECT_EQ(run_tavs_ok("print(24 / 6 / 2);"), std::string("2\n"));
    TAVS_EXPECT_EQ(run_tavs_ok("print(--5);"), std::string("5\n"));
    TAVS_EXPECT_EQ(run_tavs_ok("print(-(2 + 3) * 4);"), std::string("-20\n"));
    TAVS_EXPECT_EQ(run_tavs_ok("print(-7 / 2);\nprint(-7 % 2);\n"), std::string("-3\n-1\n"));
}

void test_expression_statements_leave_no_stack_residue() {
    const std::string output = run_tavs_ok(
        "// Expression statements compute and discard their value.\n"
        "1 + 2;\n"
        "3 * 4;\n"
        "print(5 + 6);\n");
    TAVS_EXPECT_EQ(output, std::string("11\n"));
}

void test_parse_errors_report_accurate_locations() {
    // Missing ')'
    {
        const tavs::SourceFile source("missing_paren.tavs", "print(2 + 3;\n");
        const tavs::CompileResult res = tavs::compile_source(source);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->category == tavs::ErrorCategory::Parse);
        const auto loc = source.location_of(res.error->span->offset);
        TAVS_EXPECT_EQ(loc.line, std::size_t{1});
        TAVS_EXPECT_EQ(loc.column, std::size_t{12});
        TAVS_EXPECT_TRUE(res.error->message.find("')'") != std::string::npos);
    }

    // Missing expression in print()
    {
        const tavs::SourceFile source("missing_expr.tavs", "print();\n");
        const tavs::CompileResult res = tavs::compile_source(source);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->category == tavs::ErrorCategory::Parse);
        const auto loc = source.location_of(res.error->span->offset);
        TAVS_EXPECT_EQ(loc.line, std::size_t{1});
        TAVS_EXPECT_EQ(loc.column, std::size_t{7});
        TAVS_EXPECT_TRUE(res.error->message.find("expected expression") != std::string::npos);
    }

    // Missing right operand after '+'
    {
        const tavs::SourceFile source("missing_rhs.tavs", "print(2 + );\n");
        const tavs::CompileResult res = tavs::compile_source(source);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->category == tavs::ErrorCategory::Parse);
        TAVS_EXPECT_TRUE(res.error->message.find("expected expression") != std::string::npos);
    }

    // Missing semicolon on line 2
    {
        const tavs::SourceFile source("missing_semi.tavs", "print(1);\nprint(2)\n");
        const tavs::CompileResult res = tavs::compile_source(source);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->category == tavs::ErrorCategory::Parse);
        TAVS_EXPECT_TRUE(res.error->message.find("';'") != std::string::npos);
    }
}

void test_integer_literal_range_boundaries() {
    // Valid max and min signed 64-bit literals
    TAVS_EXPECT_EQ(
        run_tavs_ok("print(9223372036854775807);"),
        std::string("9223372036854775807\n"));
    TAVS_EXPECT_EQ(
        run_tavs_ok("print(-9223372036854775808);"),
        std::string("-9223372036854775808\n"));

    // Out-of-range positive and negative literals fail cleanly at compile time
    for (const std::string& bad : {
             std::string("print(9223372036854775808);"),
             std::string("print(-9223372036854775809);"),
             std::string("print(99999999999999999999999999999);"),
             std::string("print(-(9223372036854775808));"),
         }) {
        const tavs::SourceFile source("range.tavs", bad);
        const tavs::CompileResult res = tavs::compile_source(source);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error.has_value());
        TAVS_EXPECT_TRUE(res.error->message.find("out of signed 64-bit range") != std::string::npos);
    }

    // --9223372036854775808 compiles to CONST INT64_MIN + NEG, trapping at runtime!
    {
        const tavs::SourceFile source("double_neg_min.tavs", "print(--9223372036854775808);");
        const tavs::CompileResult compiled = tavs::compile_source(source);
        TAVS_EXPECT_TRUE(compiled.ok());

        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(*compiled.module, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_TRUE(status.error->category == tavs::ErrorCategory::Runtime);
        TAVS_EXPECT_TRUE(status.error->message.find("overflow") != std::string::npos);
    }
}

void test_parser_nesting_depth_limit() {
    std::string nested = "print(";
    for (int i = 0; i < 40; ++i) {
        nested += '(';
    }
    nested += '1';
    for (int i = 0; i < 40; ++i) {
        nested += ')';
    }
    nested += ");";

    const tavs::SourceFile source("deep.tavs", nested);
    // Rejects with a smaller limit cleanly without overflowing host stack
    const tavs::CompileResult rejected = tavs::compile_source(source, tavs::ParserOptions{16});
    TAVS_EXPECT_TRUE(!rejected.ok());
    TAVS_EXPECT_TRUE(rejected.error->message.find("nesting depth") != std::string::npos);

    // Succeeds within default limit (128)
    const tavs::CompileResult accepted = tavs::compile_source(source);
    TAVS_EXPECT_TRUE(accepted.ok());
}

void test_inspect_bytecode_without_executing_and_runtime_source_mapping() {
    const tavs::SourceFile source("divzero.tavs", "print(10 / 0);\n");
    const tavs::CompileResult compiled = tavs::compile_source(source);
    TAVS_EXPECT_TRUE(compiled.ok());

    // Trapping 10 / 0 must remain unfolded; disassembling does not execute it.
    const std::string asm_text = tavs::disassemble(*compiled.module);
    TAVS_EXPECT_TRUE(asm_text.find("CONST        0  ; 10") != std::string::npos);
    TAVS_EXPECT_TRUE(asm_text.find("CONST        1  ; 0") != std::string::npos);
    TAVS_EXPECT_TRUE(asm_text.find("DIV") != std::string::npos);
    TAVS_EXPECT_TRUE(asm_text.find("PRINT") != std::string::npos);
    TAVS_EXPECT_TRUE(asm_text.find("HALT") != std::string::npos);

    // Executing maps the runtime error back to line 1, col 7 ("10 / 0").
    tavs::VM vm;
    tavs::test::OutputCapture out;
    const tavs::Status status = vm.run(*compiled.module, out.stream());
    TAVS_EXPECT_TRUE(!status.ok());
    TAVS_EXPECT_TRUE(status.error->span.has_value());
    const std::string formatted = tavs::format_diagnostic(*status.error, source);
    TAVS_EXPECT_TRUE(formatted.find("divzero.tavs:1:7: runtime error: division by zero") != std::string::npos);
    TAVS_EXPECT_TRUE(formatted.find("^^^^^^") != std::string::npos);
}

void test_m3_variables_shadowing_and_outer_assignment() {
    // Spec Section 4.2 shadowing example -> prints 99 then 5
    const std::string out = run_tavs_ok(
        "let x = 4;\n"
        "x = x + 1;\n"
        "{\n"
        "    let x = 99;\n"
        "    print(x);\n"
        "}\n"
        "print(x);\n");
    TAVS_EXPECT_EQ(out, std::string("99\n5\n"));

    // Initializer sees outer x before inner binding takes effect
    const std::string out_init = run_tavs_ok(
        "let x = 10;\n"
        "{\n"
        "    let x = x + 5;\n"
        "    print(x);\n"
        "}\n"
        "print(x);\n");
    TAVS_EXPECT_EQ(out_init, std::string("15\n10\n"));

    // Assignment inside inner block updates outer variable
    const std::string out_mut = run_tavs_ok(
        "let total = 3;\n"
        "{\n"
        "    total = total * 4;\n"
        "}\n"
        "print(total);\n");
    TAVS_EXPECT_EQ(out_mut, std::string("12\n"));
}

void test_m3_booleans_comparisons_and_precedence() {
    TAVS_EXPECT_EQ(
        parse_single_expr_sexpr("1 + 2 < 4 == true"),
        std::string("(== (< (+ 1 2) 4) true)"));

    const std::string out = run_tavs_ok(
        "let score = 12;\n"
        "let ready = true;\n"
        "print(score);\n"
        "print(ready);\n"
        "print(score > 10);\n"
        "print(score <= 12);\n"
        "print(score == 12);\n"
        "print(score != 12);\n"
        "print(ready == false);\n"
        "print(1 + 2 < 4 == true);\n"
        "score + 100;\n" // expression statement leaves no stack residue
    );
    TAVS_EXPECT_EQ(
        out,
        std::string("12\ntrue\ntrue\ntrue\ntrue\nfalse\nfalse\ntrue\n"));
}

void test_m3_chained_assignment_and_missing_initializer_rejected() {
    // Chained assignment unsupported (assignment is a statement, not an expression)
    {
        const tavs::SourceFile source("chain.tavs", "let a = 1; let b = 2; a = b = 3;");
        const tavs::CompileResult res = tavs::compile_source(source);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->category == tavs::ErrorCategory::Parse);
    }

    // Declaration without initializer rejected
    {
        const tavs::SourceFile source("no_init.tavs", "let a;");
        const tavs::CompileResult res = tavs::compile_source(source);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->category == tavs::ErrorCategory::Parse);
    }

    // Type mismatch caught with source location
    {
        const tavs::SourceFile source("type_err.tavs", "let ready = true;\nprint(ready + 1);\n");
        const tavs::CompileResult res = tavs::compile_source(source);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_TRUE(res.error->category == tavs::ErrorCategory::Type);
        const std::string msg = tavs::format_diagnostic(*res.error, source);
        TAVS_EXPECT_TRUE(msg.find("type_err.tavs:2:7: type error:") != std::string::npos);
    }
}

void test_m4_sum_loop_and_nested_control_flow() {
    // Sum 1..100 -> 5050
    const std::string sum_out = run_tavs_ok(
        "let i = 1;\n"
        "let sum = 0;\n"
        "while i <= 100 {\n"
        "    sum = sum + i;\n"
        "    i = i + 1;\n"
        "}\n"
        "print(sum);\n");
    TAVS_EXPECT_EQ(sum_out, std::string("5050\n"));

    // Nested if/else and while (sum of even numbers 1..10 = 30, odd = 25)
    const std::string nested_out = run_tavs_ok(
        "let n = 1;\n"
        "let evens = 0;\n"
        "let odds = 0;\n"
        "while n <= 10 {\n"
        "    if n % 2 == 0 {\n"
        "        evens = evens + n;\n"
        "    } else {\n"
        "        odds = odds + n;\n"
        "    }\n"
        "    n = n + 1;\n"
        "}\n"
        "print(evens);\n"
        "print(odds);\n");
    TAVS_EXPECT_EQ(nested_out, std::string("30\n25\n"));

    // Zero-iteration while loop
    TAVS_EXPECT_EQ(
        run_tavs_ok("let x = 7; while false { x = 99; } print(x);"),
        std::string("7\n"));
}

void test_m4_short_circuit_and_logical_not() {
    TAVS_EXPECT_EQ(
        parse_single_expr_sexpr("a || b && !c"),
        std::string("(|| a (&& b (! c)))"));

    // Must skip division by zero on both && and ||
    const std::string out = run_tavs_ok(
        "print(false && (1 / 0 == 0));\n"
        "print(true || (1 / 0 == 0));\n"
        "print(true && false);\n"
        "print(true && true);\n"
        "print(false || false);\n"
        "print(false || true);\n"
        "print(!true);\n"
        "print(!!true);\n");
    TAVS_EXPECT_EQ(
        out,
        std::string("false\ntrue\nfalse\ntrue\nfalse\ntrue\nfalse\ntrue\n"));
}

void test_m4_long_loop_constant_stack_and_budget_limit() {
    // 5000 iterations must keep peak operand stack depth tiny and constant
    {
        const tavs::SourceFile source(
            "long_loop.tavs",
            "let i = 0; while i < 5000 { i = i + 1; } print(i);");
        const tavs::CompileResult compiled = tavs::compile_source(source);
        TAVS_EXPECT_TRUE(compiled.ok());

        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(*compiled.module, out.stream());
        TAVS_EXPECT_TRUE(status.ok());
        TAVS_EXPECT_EQ(out.str(), std::string("5000\n"));
        TAVS_EXPECT_TRUE(vm.peak_stack_depth() <= 4);
    }

    // Infinite loop halts cleanly when an instruction budget is configured
    {
        const tavs::SourceFile source("inf.tavs", "while true {}");
        const tavs::CompileResult compiled = tavs::compile_source(source);
        TAVS_EXPECT_TRUE(compiled.ok());

        tavs::VM vm;
        tavs::test::OutputCapture out;
        tavs::VmOptions opts;
        opts.max_instructions = 500;
        const tavs::Status status = vm.run(*compiled.module, out.stream(), nullptr, opts);
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_TRUE(status.error->message.find("budget") != std::string::npos);
    }
}

void test_m5_factorial_mutual_recursion_and_frame_isolation() {
    // Factorial 1..6 (Section 4.5)
    const std::string fact_out = run_tavs_ok(
        "fn factorial(n: int) -> int {\n"
        "    if n <= 1 {\n"
        "        return 1;\n"
        "    }\n"
        "    return n * factorial(n - 1);\n"
        "}\n"
        "let i = 1;\n"
        "while i <= 6 {\n"
        "    print(factorial(i));\n"
        "    i = i + 1;\n"
        "}\n");
    TAVS_EXPECT_EQ(fact_out, std::string("1\n2\n6\n24\n120\n720\n"));

    // Forward call & mutual recursion + preserving caller locals across nested calls
    const std::string mutual_out = run_tavs_ok(
        "fn is_even(n: int) -> bool {\n"
        "    if n == 0 { return true; }\n"
        "    return is_odd(n - 1);\n"
        "}\n"
        "fn is_odd(n: int) -> bool {\n"
        "    if n == 0 { return false; }\n"
        "    return is_even(n - 1);\n"
        "}\n"
        "fn nested(a: int, b: int) -> int {\n"
        "    let saved = a * 10 + b;\n"
        "    if a > 0 {\n"
        "        let sub = nested(a - 1, b + 1);\n"
        "        return saved + sub;\n"
        "    } else {\n"
        "        return saved;\n"
        "    }\n"
        "}\n"
        "fn say_pair(x: int, y: bool) -> unit {\n"
        "    print(x);\n"
        "    if y { return; }\n"
        "    print(0);\n"
        "}\n"
        "print(is_even(6));\n"
        "print(is_even(7));\n"
        "print(nested(3, 1));\n"
        "say_pair(42, true);\n"
        "say_pair(9, false);\n");
    // nested(3,1) = 31 + nested(2,2)[22 + nested(1,3)[13 + nested(0,4)[4]]] = 31+22+13+4 = 70
    TAVS_EXPECT_EQ(mutual_out, std::string("true\nfalse\n70\n42\n9\n0\n"));
}

void test_m5_stack_trace_and_frame_depth_limit() {
    // Nested runtime error produces full source-aware call chain
    {
        const tavs::SourceFile source(
            "trace.tavs",
            "fn inner(d: int) -> int {\n"
            "    return 100 / d;\n"
            "}\n"
            "fn outer(v: int) -> int {\n"
            "    return inner(v - 3);\n"
            "}\n"
            "print(outer(3));\n");
        const tavs::CompileResult compiled = tavs::compile_source(source);
        TAVS_EXPECT_TRUE(compiled.ok());

        tavs::VM vm;
        tavs::test::OutputCapture out;
        const tavs::Status status = vm.run(*compiled.module, out.stream());
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_EQ(status.error->stack_trace.size(), std::size_t{3});
        TAVS_EXPECT_EQ(status.error->stack_trace[0].function_name, std::string("inner"));
        TAVS_EXPECT_EQ(status.error->stack_trace[1].function_name, std::string("outer"));
        TAVS_EXPECT_EQ(status.error->stack_trace[2].function_name, std::string("<entry>"));

        const std::string rendered = tavs::format_diagnostic(*status.error, source);
        TAVS_EXPECT_TRUE(rendered.find("at inner (trace.tavs:2:12)") != std::string::npos);
        TAVS_EXPECT_TRUE(rendered.find("at outer (trace.tavs:5:12)") != std::string::npos);
        TAVS_EXPECT_TRUE(rendered.find("at <entry> (trace.tavs:7:7)") != std::string::npos);
    }

    // Infinite recursion hits guest frame-depth limit without crashing host C++ stack
    {
        const tavs::SourceFile source(
            "rec.tavs",
            "fn boom(n: int) -> int { return boom(n + 1); }\n"
            "print(boom(0));\n");
        const tavs::CompileResult compiled = tavs::compile_source(source);
        TAVS_EXPECT_TRUE(compiled.ok());

        tavs::VM vm;
        tavs::test::OutputCapture out;
        tavs::VmOptions opts;
        opts.max_frame_depth = 64;
        const tavs::Status status = vm.run(*compiled.module, out.stream(), nullptr, opts);
        TAVS_EXPECT_TRUE(!status.ok());
        TAVS_EXPECT_TRUE(status.error->message.find("call stack depth") != std::string::npos);
        TAVS_EXPECT_EQ(status.error->stack_trace.size(), std::size_t{64});
    }
}

} // namespace

int main() {
    tavs::test::TestRunner runner;
    runner.add("empty_and_comment_only_sources", test_empty_and_comment_only_sources);
    runner.add("lexer_spans_and_bad_characters", test_lexer_spans_and_bad_characters);
    runner.add("ast_precedence_and_associativity", test_ast_precedence_and_associativity);
    runner.add("m2_acceptance_programs", test_m2_acceptance_programs);
    runner.add("expression_statements_leave_no_stack_residue",
               test_expression_statements_leave_no_stack_residue);
    runner.add("parse_errors_report_accurate_locations",
               test_parse_errors_report_accurate_locations);
    runner.add("integer_literal_range_boundaries", test_integer_literal_range_boundaries);
    runner.add("parser_nesting_depth_limit", test_parser_nesting_depth_limit);
    runner.add("inspect_bytecode_without_executing_and_runtime_source_mapping",
               test_inspect_bytecode_without_executing_and_runtime_source_mapping);
    runner.add("m3_variables_shadowing_and_outer_assignment",
               test_m3_variables_shadowing_and_outer_assignment);
    runner.add("m3_booleans_comparisons_and_precedence",
               test_m3_booleans_comparisons_and_precedence);
    runner.add("m3_chained_assignment_and_missing_initializer_rejected",
               test_m3_chained_assignment_and_missing_initializer_rejected);
    runner.add("m4_sum_loop_and_nested_control_flow", test_m4_sum_loop_and_nested_control_flow);
    runner.add("m4_short_circuit_and_logical_not", test_m4_short_circuit_and_logical_not);
    runner.add("m4_long_loop_constant_stack_and_budget_limit",
               test_m4_long_loop_constant_stack_and_budget_limit);
    runner.add("m5_factorial_mutual_recursion_and_frame_isolation",
               test_m5_factorial_mutual_recursion_and_frame_isolation);
    runner.add("m5_stack_trace_and_frame_depth_limit",
               test_m5_stack_trace_and_frame_depth_limit);
    return runner.run_all();
}

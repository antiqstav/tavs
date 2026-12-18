#include "bytecode/disassembler.hpp"
#include "bytecode/optimizer.hpp"
#include "bytecode/serializer.hpp"
#include "bytecode/verifier.hpp"
#include "common/source.hpp"
#include "frontend/checker.hpp"
#include "frontend/compiler.hpp"
#include "frontend/lexer.hpp"
#include "frontend/parser.hpp"
#include "test_harness.hpp"
#include "vm/debugger.hpp"
#include "vm/heap.hpp"
#include "vm/vm.hpp"

#include <sstream>
#include <string>

namespace {

std::string run_program_ok(const std::string& code,
                           bool optimize = true,
                           bool gc_stress = false,
                           tavs::GcStats* out_stats = nullptr) {
    const tavs::SourceFile sf("m8.tavs", code);
    tavs::CompileOptions copts;
    copts.optimize = optimize;
    const auto compiled = tavs::compile_source(sf, copts);
    TAVS_EXPECT_TRUE(compiled.ok());
    TAVS_EXPECT_TRUE(tavs::verify_module(*compiled.module).ok());

    tavs::VM vm;
    tavs::test::OutputCapture out;
    tavs::VmOptions vopts;
    vopts.gc_stress_mode = gc_stress;
    const tavs::Status st = vm.run(*compiled.module, out.stream(), nullptr, vopts);
    TAVS_EXPECT_TRUE(st.ok());
    if (out_stats != nullptr) {
        *out_stats = vm.gc_stats();
    }
    return out.str();
}

void test_strings_concat_equality_escapes_and_tbc_roundtrip() {
    const std::string code =
        "let a = \"hello\";\n"
        "let b = \" world\";\n"
        "let c = a + b;\n"
        "print(c);\n"
        "print(len(c));\n"
        "print(c == \"hello world\");\n"
        "print(c != \"other\");\n"
        "print(\"a\\tb\\n\\\"c\\\"\");\n";

    const tavs::SourceFile sf("strings.tavs", code);
    const auto compiled = tavs::compile_source(sf);
    TAVS_EXPECT_TRUE(compiled.ok());
    TAVS_EXPECT_TRUE(tavs::verify_module(*compiled.module).ok());

    const auto encoded = tavs::serialize_module(*compiled.module);
    TAVS_EXPECT_TRUE(encoded.ok());
    const auto decoded = tavs::deserialize_module(*encoded.bytes);
    TAVS_EXPECT_TRUE(decoded.ok());
    TAVS_EXPECT_TRUE(tavs::verify_module(*decoded.module).ok());

    tavs::VM vm;
    tavs::test::OutputCapture out;
    TAVS_EXPECT_TRUE(vm.run(*decoded.module, out.stream()).ok());
    TAVS_EXPECT_EQ(
        out.str(),
        std::string("hello world\n11\ntrue\ntrue\na\tb\n\"c\"\n"));
}

void test_arrays_indexing_mutation_nested_and_bounds() {
    const std::string out = run_program_ok(
        "let a = [10, 20, 30];\n"
        "a[1] = 25;\n"
        "push(a, 40);\n"
        "print(a);\n"
        "print(len(a));\n"
        "print(pop(a));\n"
        "print(a[0] + a[1] + a[2]);\n"
        "let empty: int[] = [];\n"
        "push(empty, 99);\n"
        "print(empty[0]);\n"
        "let grid: int[][] = [[], [1, 2], [3, 4]];\n"
        "push(grid[0], 7);\n"
        "grid[2][1] = 44;\n"
        "print(grid);\n"
        "let alias = a;\n"
        "let other = [10, 25, 30];\n"
        "print(a == alias);\n"
        "print(a == other);\n");
    TAVS_EXPECT_EQ(
        out,
        std::string("[10, 25, 30, 40]\n4\n40\n65\n99\n[[7], [1, 2], [3, 44]]\ntrue\nfalse\n"));

    // Out-of-bounds index traps cleanly
    {
        const tavs::SourceFile sf("oob.tavs", "let a = [1, 2]; print(a[2]);");
        const auto compiled = tavs::compile_source(sf);
        TAVS_EXPECT_TRUE(compiled.ok());
        tavs::VM vm;
        tavs::test::OutputCapture cap;
        const auto st = vm.run(*compiled.module, cap.stream());
        TAVS_EXPECT_TRUE(!st.ok());
        TAVS_EXPECT_TRUE(st.error->message.find("out of bounds") != std::string::npos);
    }

    // Popping from empty array traps cleanly
    {
        const tavs::SourceFile sf("pop_empty.tavs", "let a: int[] = []; print(pop(a));");
        const auto compiled = tavs::compile_source(sf);
        TAVS_EXPECT_TRUE(compiled.ok());
        tavs::VM vm;
        tavs::test::OutputCapture cap;
        const auto st = vm.run(*compiled.module, cap.stream());
        TAVS_EXPECT_TRUE(!st.ok());
        TAVS_EXPECT_TRUE(st.error->message.find("empty array") != std::string::npos);
    }
}

void test_gc_stress_nested_calls_bounded_memory_and_cycles() {
    // 1. Direct cycle reclamation check on Heap (mark-and-sweep must reclaim cyclic ObjArrays).
    {
        tavs::Heap heap;
        tavs::ObjArray* a = heap.alloc_array({}, nullptr);
        tavs::TempRootGuard guard_a(heap, a);
        tavs::ObjArray* b = heap.alloc_array({}, nullptr);
        tavs::TempRootGuard guard_b(heap, b);

        // Form a cycle: a -> b -> a
        a->elements.push_back(tavs::Value::from_object(b));
        b->elements.push_back(tavs::Value::from_object(a));

        // While rooted, both survive collection.
        heap.collect(nullptr);
        TAVS_EXPECT_EQ(heap.stats().live_objects, std::size_t{2});
    }
    // Verify with explicit manual pop so we can inspect stats after unrooting:
    {
        tavs::Heap heap;
        tavs::ObjArray* a = heap.alloc_array({}, nullptr);
        heap.push_temp_root(a);
        tavs::ObjArray* b = heap.alloc_array({}, nullptr);
        a->elements.push_back(tavs::Value::from_object(b));
        b->elements.push_back(tavs::Value::from_object(a));

        heap.collect(nullptr); // Only `a` is rooted; `b` survives via `a -> b`.
        TAVS_EXPECT_EQ(heap.stats().live_objects, std::size_t{2});

        heap.pop_temp_root();  // Cycle is now completely unreachable!
        heap.collect(nullptr);
        TAVS_EXPECT_EQ(heap.stats().live_objects, std::size_t{0});
        TAVS_EXPECT_EQ(heap.stats().live_bytes, std::size_t{0});
    }

    // 2. GC stress mode (collect on EVERY allocation) during nested recursive string/array ops
    {
        const std::string code =
            "fn repeat(s: string, n: int) -> string {\n"
            "    if n <= 0 { return \"\"; }\n"
            "    return s + repeat(s, n - 1);\n"
            "}\n"
            "let xs = [repeat(\"a\", 3), repeat(\"b\", 2)];\n"
            "push(xs, xs[0] + xs[1]);\n"
            "print(xs[2]);\n";
        tavs::GcStats stats{};
        const std::string out = run_program_ok(code, /*optimize=*/false, /*gc_stress=*/true, &stats);
        TAVS_EXPECT_EQ(out, std::string("aaabb\n"));
        TAVS_EXPECT_TRUE(stats.total_collections >= 10);
    }

    // 3. Repeated allocations in a loop keep retained live bytes bounded (garbage is reclaimed)
    {
        const std::string code =
            "fn make_garbage(k: int) -> int {\n"
            "    let tmp = [k, k + 1, k + 2, k + 3];\n"
            "    let s = \"abcdefghij\" + \"0123456789\";\n"
            "    return len(tmp) + len(s);\n"
            "}\n"
            "let i = 0;\n"
            "let sum = 0;\n"
            "while i < 1500 {\n"
            "    sum = sum + make_garbage(i);\n"
            "    i = i + 1;\n"
            "}\n"
            "print(sum);\n";
        tavs::GcStats stats{};
        const std::string out = run_program_ok(code, /*optimize=*/true, /*gc_stress=*/false, &stats);
        TAVS_EXPECT_EQ(out, std::string("36000\n"));
        TAVS_EXPECT_TRUE(stats.total_collections >= 1);
        // Peak retained bytes must stay far below total allocated bytes across 1500 iterations.
        TAVS_EXPECT_TRUE(stats.live_bytes < 128u * 1024u);
    }
}

void test_break_and_continue_in_loops() {
    const std::string out = run_program_ok(
        "let i = 0;\n"
        "let sum = 0;\n"
        "while i < 10 {\n"
        "    i = i + 1;\n"
        "    if i % 2 == 0 { continue; }\n"
        "    if i > 7 { break; }\n"
        "    sum = sum + i;\n"
        "}\n"
        "print(sum);\n");
    // 1 + 3 + 5 + 7 = 16
    TAVS_EXPECT_EQ(out, std::string("16\n"));

    // break/continue outside while must fail statically
    {
        const tavs::SourceFile sf("bad_brk.tavs", "break;\ncontinue;\n");
        const auto res = tavs::check_source(sf);
        TAVS_EXPECT_TRUE(!res.ok());
        TAVS_EXPECT_EQ(res.errors.size(), std::size_t{2});
    }
}

void test_local_slot_reuse_across_sibling_blocks() {
    const tavs::SourceFile sf(
        "reuse.tavs",
        "let outer = 1;\n"
        "{ let a = 10; print(a); }\n"
        "{ let b = 20; print(b); }\n"
        "{ let c = 30; print(c); }\n"
        "{ let flag = true; print(flag); }\n"
        "print(outer);\n");

    const auto checked = tavs::check_source(sf);
    TAVS_EXPECT_TRUE(checked.ok());
    // outer (slot 0, int), a/b/c all reuse slot 1 (int), flag uses slot 2 (bool) -> 3 total, not 5!
    TAVS_EXPECT_EQ(checked.checked->local_count(), std::size_t{3});

    const std::string out = run_program_ok(sf.text());
    TAVS_EXPECT_EQ(out, std::string("10\n20\n30\ntrue\n1\n"));
}

void test_multi_error_recovery_lexer_parser_and_checker() {
    // Lexer collects multiple invalid characters
    {
        const tavs::SourceFile sf("lex_multi.tavs", "let a = @;\nlet b = $;\n");
        const auto lexed = tavs::lex(sf);
        TAVS_EXPECT_TRUE(!lexed.ok());
        TAVS_EXPECT_TRUE(lexed.errors.size() >= 2);
    }

    // Parser recovers across statements and reports multiple syntax errors
    {
        const tavs::SourceFile sf(
            "parse_multi.tavs",
            "print(1 + );\n"
            "let x = 2;\n"
            "print(3 * );\n");
        const auto lexed = tavs::lex(sf);
        TAVS_EXPECT_TRUE(lexed.ok());
        const auto parsed = tavs::parse(lexed.tokens);
        TAVS_EXPECT_TRUE(!parsed.ok());
        TAVS_EXPECT_TRUE(parsed.errors.size() >= 2);
    }

    // Checker reports multiple independent name & type errors across statements/functions
    {
        const tavs::SourceFile sf(
            "check_multi.tavs",
            "fn bad(x: int) -> int { return true; }\n"
            "let a = 1 + false;\n"
            "print(unknown_var);\n"
            "if 123 { print(1); }\n");
        const auto checked = tavs::check_source(sf);
        TAVS_EXPECT_TRUE(!checked.ok());
        TAVS_EXPECT_TRUE(checked.errors.size() >= 4);
    }
}

void test_constant_folding_and_peephole_optimizer_safety() {
    // 1. Constant arithmetic folds down to a single CONST
    {
        const tavs::SourceFile sf("fold.tavs", "print((2 + 3) * 4 + 10 / 2);\n");
        const auto unopt = tavs::compile_source(sf, tavs::CompileOptions{tavs::ParserOptions{}, false});
        const auto opt = tavs::compile_source(sf, tavs::CompileOptions{tavs::ParserOptions{}, true});
        TAVS_EXPECT_TRUE(unopt.ok() && opt.ok());
        TAVS_EXPECT_TRUE(tavs::verify_module(*opt.module).ok());

        // Optimized bytecode must be strictly smaller and produce identical output ("25\n")
        const std::size_t unopt_bytes = unopt.module->functions[0].chunk.code().size();
        const std::size_t opt_bytes = opt.module->functions[0].chunk.code().size();
        TAVS_EXPECT_TRUE(opt_bytes < unopt_bytes);

        TAVS_EXPECT_EQ(run_program_ok(sf.text(), false), std::string("25\n"));
        TAVS_EXPECT_EQ(run_program_ok(sf.text(), true), std::string("25\n"));
    }

    // 2. Optimizer preserves short-circuit safety and does NOT eagerly fold trapping ops
    {
        TAVS_EXPECT_EQ(run_program_ok("print(false && (1 / 0 == 0));", true), std::string("false\n"));
        TAVS_EXPECT_EQ(run_program_ok("if false { print(1 / 0); } print(7);", true), std::string("7\n"));

        const tavs::SourceFile trap_sf("trap.tavs", "print(9223372036854775807 + 1);");
        const auto compiled = tavs::compile_source(trap_sf, tavs::CompileOptions{tavs::ParserOptions{}, true});
        TAVS_EXPECT_TRUE(compiled.ok()); // Must compile, NOT error out or UB during folding
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const auto st = vm.run(*compiled.module, out.stream());
        TAVS_EXPECT_TRUE(!st.ok());
        TAVS_EXPECT_TRUE(st.error->message.find("overflow") != std::string::npos);
    }

    // 3. Peephole optimizer removes redundant JUMP-to-next and deduplicates constants
    {
        tavs::Module mod;
        mod.entry_function = 0;
        tavs::Function entry;
        entry.name = "<entry>";
        entry.return_type = tavs::Type::Unit();
        const auto c1 = entry.chunk.add_constant(tavs::Constant::from_int(7));
        const auto c2 = entry.chunk.add_constant(tavs::Constant::from_int(7)); // duplicate!
        entry.chunk.emit_const(*c1);
        const auto j = entry.chunk.emit_jump(tavs::OpCode::JUMP);
        (void)entry.chunk.patch_jump(j, entry.chunk.code().size()); // jumps to next instruction!
        entry.chunk.emit_const(*c2);
        entry.chunk.emit_op(tavs::OpCode::ADD);
        entry.chunk.emit_op(tavs::OpCode::PRINT);
        entry.chunk.emit_op(tavs::OpCode::HALT);
        mod.functions.push_back(std::move(entry));

        const tavs::OptimizeStats stats = tavs::optimize_module(mod);
        TAVS_EXPECT_EQ(stats.redundant_jumps_removed, std::size_t{1});
        TAVS_EXPECT_EQ(stats.constants_deduplicated, std::size_t{1});
        TAVS_EXPECT_TRUE(tavs::verify_module(mod).ok());

        tavs::VM vm;
        tavs::test::OutputCapture out;
        TAVS_EXPECT_TRUE(vm.run(mod, out.stream()).ok());
        TAVS_EXPECT_EQ(out.str(), std::string("14\n"));
    }
}

void test_interactive_debugger_breakpoints_stepping_and_inspection() {
    const tavs::SourceFile sf(
        "dbg.tavs",
        "fn double_it(n: int) -> int {\n"   // line 1
        "    let res = n * 2;\n"             // line 2
        "    return res;\n"                  // line 3
        "}\n"                                // line 4
        "let x = 21;\n"                      // line 5
        "let y = double_it(x);\n"            // line 6
        "print(y);\n");                      // line 7

    const auto compiled =
        tavs::compile_source(sf, tavs::CompileOptions{tavs::ParserOptions{}, false});
    TAVS_EXPECT_TRUE(compiled.ok());
    TAVS_EXPECT_TRUE(tavs::verify_module(*compiled.module).ok());

    std::istringstream cmds(
        "break 3\n"
        "continue\n"
        "where\n"
        "locals\n"
        "bt\n"
        "stack\n"
        "heap\n"
        "step\n"
        "stepi\n"
        "continue\n");

    std::ostringstream dbg_out;
    tavs::test::OutputCapture prog_out;

    tavs::Debugger dbg(*compiled.module, &sf);
    const tavs::Status st = dbg.run_session(cmds, dbg_out, prog_out.stream());
    TAVS_EXPECT_TRUE(st.ok());
    TAVS_EXPECT_EQ(prog_out.str(), std::string("42\n"));

    const std::string log = dbg_out.str();
    TAVS_EXPECT_TRUE(log.find("Breakpoint hit.") != std::string::npos);
    TAVS_EXPECT_TRUE(log.find("[double_it]") != std::string::npos);
    TAVS_EXPECT_TRUE(log.find("dbg.tavs:3") != std::string::npos);
    TAVS_EXPECT_TRUE(log.find("[0] (int) = 21") != std::string::npos);
    TAVS_EXPECT_TRUE(log.find("[1] (int) = 42") != std::string::npos);
    TAVS_EXPECT_TRUE(log.find("#0 double_it") != std::string::npos);
    TAVS_EXPECT_TRUE(log.find("#1 <entry>") != std::string::npos);
}

} // namespace

int main() {
    tavs::test::TestRunner runner;
    runner.add("strings_concat_equality_escapes_and_tbc_roundtrip",
               test_strings_concat_equality_escapes_and_tbc_roundtrip);
    runner.add("arrays_indexing_mutation_nested_and_bounds",
               test_arrays_indexing_mutation_nested_and_bounds);
    runner.add("gc_stress_nested_calls_bounded_memory_and_cycles",
               test_gc_stress_nested_calls_bounded_memory_and_cycles);
    runner.add("break_and_continue_in_loops", test_break_and_continue_in_loops);
    runner.add("local_slot_reuse_across_sibling_blocks", test_local_slot_reuse_across_sibling_blocks);
    runner.add("multi_error_recovery_lexer_parser_and_checker",
               test_multi_error_recovery_lexer_parser_and_checker);
    runner.add("constant_folding_and_peephole_optimizer_safety",
               test_constant_folding_and_peephole_optimizer_safety);
    runner.add("interactive_debugger_breakpoints_stepping_and_inspection",
               test_interactive_debugger_breakpoints_stepping_and_inspection);
    return runner.run_all();
}

#include "bytecode/module.hpp"
#include "bytecode/opcode.hpp"
#include "bytecode/serializer.hpp"
#include "bytecode/verifier.hpp"
#include "common/source.hpp"
#include "frontend/compiler.hpp"
#include "test_harness.hpp"
#include "vm/decimal_math.hpp"
#include "vm/vm.hpp"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace {

std::string run_program_ok(const std::string& code, bool optimize = true) {
    const tavs::SourceFile sf("fin.tavs", code);
    const auto compiled = tavs::compile_source(sf, tavs::CompileOptions{tavs::ParserOptions{}, optimize});
    TAVS_EXPECT_TRUE(compiled.ok());
    TAVS_EXPECT_TRUE(tavs::verify_module(*compiled.module).ok());

    tavs::VM vm;
    tavs::test::OutputCapture out;
    const auto st = vm.run(*compiled.module, out.stream());
    TAVS_EXPECT_TRUE(st.ok());
    return out.str();
}

tavs::Status run_program_status(const std::string& code, bool optimize = true) {
    const tavs::SourceFile sf("fin.tavs", code);
    const auto compiled = tavs::compile_source(sf, tavs::CompileOptions{tavs::ParserOptions{}, optimize});
    TAVS_EXPECT_TRUE(compiled.ok());
    TAVS_EXPECT_TRUE(tavs::verify_module(*compiled.module).ok());

    tavs::VM vm;
    tavs::test::OutputCapture out;
    return vm.run(*compiled.module, out.stream());
}

void expect_compile_fail(const std::string& code,
                         tavs::ErrorCategory cat,
                         const std::string& substr) {
    const tavs::SourceFile sf("err.tavs", code);
    const auto compiled = tavs::compile_source(sf);
    TAVS_EXPECT_TRUE(!compiled.ok());
    TAVS_EXPECT_TRUE(compiled.error.has_value());
    TAVS_EXPECT_TRUE(compiled.error->category == cat);
    TAVS_EXPECT_TRUE(compiled.error->message.find(substr) != std::string::npos);
}

void test_dec_bankers_rounding_and_128bit_boundaries() {
    // Exact IEEE Round Half-to-Even ties for mul, div, and dec_round
    const std::string code =
        "print(0.0005d * 0.5000d);\n"      // 0.00025 -> 0.0002 (even)
        "print(0.0007d * 0.5000d);\n"      // 0.00035 -> 0.0004 (even)
        "print(-0.0005d * 0.5000d);\n"     // -0.00025 -> -0.0002 (even)
        "print(-0.0007d * 0.5000d);\n"     // -0.00035 -> -0.0004 (even)
        "print(0.0001d / 2.0000d);\n"      // 0.00005 -> 0.0000 (even)
        "print(0.0003d / 2.0000d);\n"      // 0.00015 -> 0.0002 (even)
        "print(dec_round(1.0050d, 2));\n"  // 1.0000 (even)
        "print(dec_round(1.0150d, 2));\n"  // 1.0200 (even)
        "print(dec_round(-1.0050d, 2));\n" // -1.0000 (even)
        "print(dec_round(-1.0150d, 2));\n" // -1.0200 (even)
        "print(dec_round(2.5000d, 0));\n"  // 2.0000 (even)
        "print(dec_round(3.5000d, 0));\n"  // 4.0000 (even)
        "print(dec_abs(-42.1250d));\n"
        // 128-bit intermediate (10^13 * 10^6 = 10^19 > INT64_MAX), final 10^15 fits in int64!
        "print(1000000000.0000d * 100.0000d);\n"
        "print(100000000000.0000d / 100.0000d);\n";

    const std::string expected =
        "0.0002\n"
        "0.0004\n"
        "-0.0002\n"
        "-0.0004\n"
        "0.0000\n"
        "0.0002\n"
        "1.0000\n"
        "1.0200\n"
        "-1.0000\n"
        "-1.0200\n"
        "2.0000\n"
        "4.0000\n"
        "42.1250\n"
        "100000000000.0000\n"
        "1000000000.0000\n";

    // Optimized (constant-folded) and unoptimized (VM executed) MUST match bit-for-bit!
    TAVS_EXPECT_EQ(run_program_ok(code, true), expected);
    TAVS_EXPECT_EQ(run_program_ok(code, false), expected);

    // Direct 128-bit overflow & invalid scale runtime checks
    TAVS_EXPECT_TRUE(!run_program_status("print(1.0d / 0.0d);", true).ok());
    TAVS_EXPECT_TRUE(!run_program_status("print(dec_round(1.2345d, -1));", false).ok());
    TAVS_EXPECT_TRUE(!run_program_status("print(dec_round(1.2345d, 5));", false).ok());
    TAVS_EXPECT_TRUE(!run_program_status("print(dec_from_int(9223372036854775807));", false).ok());

    // Overflow in dec_mul when scaled result exceeds INT64_MAX
    TAVS_EXPECT_TRUE(!run_program_status("print(100000000000.0000d * 100000000000.0000d);", false).ok());

    // Trapping decimal expression in dead branch MUST NOT fold into eager error
    TAVS_EXPECT_EQ(run_program_ok("if false { print(1.0d / 0.0d); } print(7.5d);", true), "7.5000\n");

    // Literal with >4 fractional digits rejected at compile time
    expect_compile_fail("let x = 1.12345d;", tavs::ErrorCategory::Parse, "scale 4");
}

void test_f64_semantics_no_implicit_mixing_and_conversions() {
    // Reject all implicit mixing between int, dec, and f64
    expect_compile_fail("print(1 + 1.0);", tavs::ErrorCategory::Type, "'+'");
    expect_compile_fail("print(1 + 1.0d);", tavs::ErrorCategory::Type, "'+'");
    expect_compile_fail("print(1.0d + 1.0);", tavs::ErrorCategory::Type, "'+'");
    expect_compile_fail("print(1.0d - 1);", tavs::ErrorCategory::Type, "'-'");
    expect_compile_fail("print(1.0 == 1);", tavs::ErrorCategory::Type, "same value type");
    expect_compile_fail("print(1.0d < 1.0);", tavs::ErrorCategory::Type, "'<'");

    // Explicit conversions and IEEE-754 NaN rules
    const std::string code =
        "let a = int_to_f64(9);\n"
        "print(f64_to_int(f64_sqrt(a)));\n"
        "print(f64_to_dec(12.34565));\n" // Half-to-Even: 12.34565 -> 12.3456? Wait: binary float check
        "print(f64_to_dec(12.5));\n"
        "print(dec_to_f64(2.5000d) == 2.5);\n"
        "let nan = 0.0 / 0.0;\n"
        "print(nan == nan);\n"
        "print(nan != nan);\n"
        "print(nan < 0.0);\n"
        "print(nan <= 0.0);\n"
        "print(nan > 0.0);\n"
        "print(nan >= 0.0);\n"
        "print(-0.0 == 0.0);\n";

    // Check NaN/Inf conversion rejection
    TAVS_EXPECT_TRUE(!run_program_status("let x = 0.0 / 0.0; print(f64_to_int(x));", false).ok());
    TAVS_EXPECT_TRUE(!run_program_status("let x = 1.0 / 0.0; print(f64_to_int(x));", false).ok());
    TAVS_EXPECT_TRUE(!run_program_status("let x = 0.0 / 0.0; print(f64_to_dec(x));", false).ok());
    TAVS_EXPECT_TRUE(!run_program_status("let x = 1.0 / 0.0; print(f64_to_dec(x));", false).ok());
    TAVS_EXPECT_TRUE(!run_program_status("print(f64_to_dec(1e20));", false).ok());

    const std::string out_opt = run_program_ok(code, true);
    const std::string out_noopt = run_program_ok(code, false);
    TAVS_EXPECT_EQ(out_opt, out_noopt);
    TAVS_EXPECT_TRUE(out_opt.find("3\n") != std::string::npos);
    TAVS_EXPECT_TRUE(out_opt.find("12.5000\ntrue\nfalse\ntrue\nfalse\nfalse\nfalse\nfalse\ntrue\n") !=
                     std::string::npos);
}

void test_borrowed_view_safety_and_immutability() {
    // Immutable view cannot be mutated
    expect_compile_fail(
        "fn f(v: view<int>) -> unit { v[0] = 5; }",
        tavs::ErrorCategory::Type,
        "immutable borrowed view");

    // Borrowed view cannot be returned
    expect_compile_fail(
        "fn f(v: view<int>) -> view<int> { return v; }",
        tavs::ErrorCategory::Type,
        "cannot escape via function return");

    // Borrowed view cannot escape into a heap array
    expect_compile_fail(
        "fn f(v: view<int>) -> int { let a = [v]; return len(a); }",
        tavs::ErrorCategory::Type,
        "array elements cannot have type");

    // Borrowed view cannot be compared with == or !=
    expect_compile_fail(
        "fn f(a: view<int>, b: view<int>) -> bool { return a == b; }",
        tavs::ErrorCategory::Type,
        "same value type");

    // Borrowed view bounds checks & zero-copy execution via VM::call_function
    const tavs::SourceFile sf(
        "view_test.tavs",
        "export @noalloc fn sum_at(v: view<int>, idx: int) -> int {\n"
        "    return len(v) + v[idx];\n"
        "}\n");
    const auto compiled = tavs::compile_source(sf);
    TAVS_EXPECT_TRUE(compiled.ok());
    TAVS_EXPECT_TRUE(tavs::verify_module(*compiled.module).ok());

    const std::vector<std::int64_t> data = {10, 20, 30};
    tavs::VM vm;
    tavs::test::OutputCapture out;

    // Valid read
    {
        std::vector<tavs::BorrowedViewDescriptor> views = {
            {tavs::ValueKind::ViewInt, data.data(), data.size(), 0, true},
        };
        std::vector<tavs::Value> args = {
            tavs::Value::from_view(tavs::ViewHandle{tavs::ValueKind::ViewInt, 0, 0}),
            tavs::Value::from_int(2),
        };
        const auto res = vm.call_function(*compiled.module, 1, args, views, out.stream());
        TAVS_EXPECT_TRUE(res.status.ok());
        TAVS_EXPECT_EQ(res.return_value->as_int(), std::int64_t{33});
        TAVS_EXPECT_EQ(res.profile.vm_heap_allocations, std::uint64_t{0});
        TAVS_EXPECT_EQ(res.profile.borrowed_views_bound, std::size_t{1});
    }

    // Out-of-bounds negative & upper bound
    for (std::int64_t bad_idx : {std::int64_t{-1}, std::int64_t{3}}) {
        std::vector<tavs::BorrowedViewDescriptor> views = {
            {tavs::ValueKind::ViewInt, data.data(), data.size(), 0, true},
        };
        std::vector<tavs::Value> args = {
            tavs::Value::from_view(tavs::ViewHandle{tavs::ValueKind::ViewInt, 0, 0}),
            tavs::Value::from_int(bad_idx),
        };
        const auto res = vm.call_function(*compiled.module, 1, args, views, out.stream());
        TAVS_EXPECT_TRUE(!res.status.ok());
        TAVS_EXPECT_TRUE(res.status.error->message.find("out of bounds") != std::string::npos);
    }
}

void test_noalloc_checked_in_checker_verifier_and_vm() {
    // 1. Static checker rejects direct & transitive allocations in @noalloc
    expect_compile_fail(
        "@noalloc fn f() -> int { let s = \"hi\"; return len(s); }",
        tavs::ErrorCategory::Type,
        "@noalloc");
    expect_compile_fail(
        "@noalloc fn f() -> int { let a = [1, 2]; return len(a); }",
        tavs::ErrorCategory::Type,
        "@noalloc");
    expect_compile_fail(
        "@noalloc fn f(a: int[]) -> unit { push(a, 1); }",
        tavs::ErrorCategory::Type,
        "@noalloc");
    expect_compile_fail(
        "fn alloc_helper() -> int { let a = [1]; return len(a); }\n"
        "@noalloc fn caller() -> int { return alloc_helper(); }\n",
        tavs::ErrorCategory::Type,
        "cannot call allocating function");

    // 2. Verifier rejects hand-crafted @noalloc bytecode that emits NEW_ARRAY or calls non-@noalloc
    {
        tavs::Module m;
        m.entry_function = 0;

        tavs::Function entry;
        entry.name = "<entry>";
        entry.return_type = tavs::Type::Unit();
        entry.chunk.emit_op(tavs::OpCode::HALT);

        tavs::Function bad_na;
        bad_na.name = "bad_na";
        bad_na.is_noalloc = true;
        bad_na.return_type = tavs::Type::Int();
        const auto c1 = bad_na.chunk.add_constant(tavs::Constant::from_int(1));
        bad_na.chunk.emit_const(*c1);
        bad_na.chunk.emit_new_array(1);
        bad_na.chunk.emit_op(tavs::OpCode::LEN);
        bad_na.chunk.emit_op(tavs::OpCode::RET_VALUE);

        m.functions.push_back(std::move(entry));
        m.functions.push_back(std::move(bad_na));

        const auto v = tavs::verify_module(m);
        TAVS_EXPECT_TRUE(!v.ok());
        TAVS_EXPECT_TRUE(v.error->message.find("@noalloc") != std::string::npos);

        // 3. Even if executed unverified directly in VM, runtime noalloc_depth catches it!
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const auto res = vm.call_function(m, 1, {}, {}, out.stream());
        TAVS_EXPECT_TRUE(!res.status.ok());
        TAVS_EXPECT_TRUE(res.status.error->message.find("@noalloc") != std::string::npos);
    }
}

void test_versioned_modules_imports_cycles_and_tbc_v3() {
    namespace fs = std::filesystem;

    // 1. Real multi-file financial module compiles, verifies, and round-trips .tbc v3.0
    const fs::path portfolio = fs::path(TAVS_SOURCE_DIR) / "examples" / "finance" / "portfolio.tavs";
    const auto compiled = tavs::compile_file(portfolio.string());
    TAVS_EXPECT_TRUE(compiled.ok());
    TAVS_EXPECT_TRUE(tavs::verify_module(*compiled.module).ok());
    TAVS_EXPECT_EQ(compiled.module->metadata.compiler_version, std::string("3.0.0"));
    TAVS_EXPECT_EQ(compiled.module->metadata.dec_scale, std::uint32_t{10000});
    TAVS_EXPECT_EQ(compiled.module->metadata.dependencies.size(), std::size_t{1});

    // Serialize BOTH with debug info and stripped (--strip-debug); exports & @noalloc MUST survive!
    for (bool dbg : {true, false}) {
        const auto ser = tavs::serialize_module(*compiled.module, tavs::SerializeOptions{dbg});
        TAVS_EXPECT_TRUE(ser.ok());
        const auto deser = tavs::deserialize_module(*ser.bytes);
        TAVS_EXPECT_TRUE(deser.ok());
        TAVS_EXPECT_TRUE(tavs::verify_module(*deser.module).ok());
        TAVS_EXPECT_EQ(deser.module->metadata.dependencies.size(), std::size_t{1});

        bool found_pnl = false;
        for (const auto& fn : deser.module->functions) {
            if (fn.name == "portfolio_net_pnl") {
                found_pnl = true;
                TAVS_EXPECT_TRUE(fn.is_exported);
                TAVS_EXPECT_TRUE(fn.is_noalloc);
            }
        }
        TAVS_EXPECT_TRUE(found_pnl);
    }

    // 2. Incompatible dec_scale and rounding_mode bytes rejected by v3.0 decoder
    {
        const auto ser = tavs::serialize_module(*compiled.module, tavs::SerializeOptions{false});
        TAVS_EXPECT_TRUE(ser.ok());
        // Header(16) + compiler_version("3.0.0": 4 + 5 = 9) = offset 25 -> dec_scale (4 bytes), rmode (1 byte)
        auto bad_scale = *ser.bytes;
        bad_scale[25] = 1; // corrupt scale
        const auto r1 = tavs::deserialize_module(bad_scale);
        TAVS_EXPECT_TRUE(!r1.ok());
        TAVS_EXPECT_TRUE(r1.error->message.find("scale") != std::string::npos);

        auto bad_rmode = *ser.bytes;
        bad_rmode[29] = 9; // unknown rounding mode
        const auto r2 = tavs::deserialize_module(bad_rmode);
        TAVS_EXPECT_TRUE(!r2.ok());
        TAVS_EXPECT_TRUE(r2.error->message.find("rounding") != std::string::npos);
    }

    // 3. Circular import rejection & diamond import deduplication using temp dir
    const fs::path tmp_dir = fs::temp_directory_path() / "tavs_v3_import_tests";
    fs::create_directories(tmp_dir);
    {
        std::ofstream(tmp_dir / "cyc_a.tavs") << "import \"cyc_b.tavs\";\nfn fa() -> int { return 1; }\n";
        std::ofstream(tmp_dir / "cyc_b.tavs") << "import \"cyc_a.tavs\";\nfn fb() -> int { return 2; }\n";
        const auto cyc = tavs::compile_file((tmp_dir / "cyc_a.tavs").string());
        TAVS_EXPECT_TRUE(!cyc.ok());
        TAVS_EXPECT_TRUE(cyc.error->message.find("circular import") != std::string::npos);
    }
    {
        std::ofstream(tmp_dir / "common.tavs") << "@noalloc fn base_val() -> int { return 21; }\n";
        std::ofstream(tmp_dir / "left.tavs") << "import \"common.tavs\";\n@noalloc fn lval() -> int { return base_val(); }\n";
        std::ofstream(tmp_dir / "right.tavs") << "import \"common.tavs\";\n@noalloc fn rval() -> int { return base_val(); }\n";
        std::ofstream(tmp_dir / "diamond.tavs")
            << "import \"left.tavs\";\nimport \"right.tavs\";\n"
            << "export @noalloc fn total() -> int { return lval() + rval(); }\n";
        const auto dia = tavs::compile_file((tmp_dir / "diamond.tavs").string());
        TAVS_EXPECT_TRUE(dia.ok());
        TAVS_EXPECT_TRUE(tavs::verify_module(*dia.module).ok());
    }
    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
}

} // namespace

int main() {
    tavs::test::TestRunner runner;
    runner.add("dec_bankers_rounding_and_128bit_boundaries",
               test_dec_bankers_rounding_and_128bit_boundaries);
    runner.add("f64_semantics_no_implicit_mixing_and_conversions",
               test_f64_semantics_no_implicit_mixing_and_conversions);
    runner.add("borrowed_view_safety_and_immutability",
               test_borrowed_view_safety_and_immutability);
    runner.add("noalloc_checked_in_checker_verifier_and_vm",
               test_noalloc_checked_in_checker_verifier_and_vm);
    runner.add("versioned_modules_imports_cycles_and_tbc_v3",
               test_versioned_modules_imports_cycles_and_tbc_v3);
    return runner.run_all();
}

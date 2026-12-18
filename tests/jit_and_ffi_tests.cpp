#include "bytecode/verifier.hpp"
#include "common/source.hpp"
#include "frontend/compiler.hpp"
#include "native/jit_x64.hpp"
#include "tavs_c.h"
#include "test_harness.hpp"
#include "vm/vm.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

namespace {

std::uint16_t find_fn_index(const tavs::Module& mod, const std::string& name) {
    for (std::size_t i = 0; i < mod.functions.size(); ++i) {
        if (mod.functions[i].name == name) {
            return static_cast<std::uint16_t>(i);
        }
    }
    TAVS_EXPECT_TRUE(false);
    return 0;
}

void assert_vm_and_jit_agree(const tavs::Module& mod,
                             const tavs::NativeEngine& jit,
                             const std::string& fn_name,
                             const std::vector<tavs::Value>& args,
                             const std::vector<tavs::BorrowedViewDescriptor>& views = {},
                             const tavs::VmOptions& opts = {}) {
    const std::uint16_t idx = find_fn_index(mod, fn_name);
    TAVS_EXPECT_TRUE(jit.has_function(idx));

    tavs::VM vm;
    tavs::test::OutputCapture out;
    const tavs::HostCallResult vm_res = vm.call_function(mod, idx, args, views, out.stream(), nullptr, opts);
    const tavs::HostCallResult jit_res = jit.call_function(mod, idx, args, views, opts);

    TAVS_EXPECT_EQ(vm_res.status.ok(), jit_res.status.ok());
    if (vm_res.status.ok()) {
        TAVS_EXPECT_EQ(vm_res.return_value.has_value(), jit_res.return_value.has_value());
        if (vm_res.return_value.has_value()) {
            const tavs::Value& a = *vm_res.return_value;
            const tavs::Value& b = *jit_res.return_value;
            TAVS_EXPECT_TRUE(a.kind() == b.kind());
            if (a.is_int()) TAVS_EXPECT_EQ(a.as_int(), b.as_int());
            else if (a.is_bool()) TAVS_EXPECT_EQ(a.as_bool(), b.as_bool());
            else if (a.is_dec()) TAVS_EXPECT_EQ(a.as_dec_raw(), b.as_dec_raw());
            else if (a.is_f64()) {
                if (std::isnan(a.as_f64())) {
                    TAVS_EXPECT_TRUE(std::isnan(b.as_f64()));
                } else {
                    TAVS_EXPECT_EQ(std::bit_cast<std::uint64_t>(a.as_f64()),
                                   std::bit_cast<std::uint64_t>(b.as_f64()));
                }
            }
        }
        TAVS_EXPECT_EQ(jit_res.profile.vm_heap_allocations, std::uint64_t{0});
    }
}

void test_native_jit_vs_vm_parity_valid_programs() {
    if (!tavs::NativeEngine::is_supported()) {
        return; // Gracefully skipped on non-x86-64 hosts
    }

    const tavs::SourceFile sf(
        "jit_parity.tavs",
        "@noalloc fn fact(n: int) -> int {\n"
        "    if n <= 1 { return 1; }\n"
        "    return n * fact(n - 1);\n"
        "}\n"
        "@noalloc fn int_ops(a: int, b: int) -> int {\n"
        "    let x = (a + b) * (a - b);\n"
        "    let q = x / (b + 1);\n"
        "    let r = x % (b + 1);\n"
        "    return -q + r + fact(6);\n"
        "}\n"
        "@noalloc fn logic_short_circuit(x: int) -> bool {\n"
        "    return (x != 0 && (100 / x) > 5) || !(x == 0);\n"
        "}\n"
        "@noalloc fn dec_ops(a: dec, b: dec, n: int) -> dec {\n"
        "    let s = dec_from_int(n);\n"
        "    let p = (a * b) + dec_abs(-0.0005d * 0.5000d);\n"
        "    let d = dec_round(p / s, 2);\n"
        "    if d >= 0.0000d && d < 100000.0000d {\n"
        "        return d - (-0.2500d);\n"
        "    }\n"
        "    return 0.0000d;\n"
        "}\n"
        "@noalloc fn f64_ops(x: f64, y: f64) -> f64 {\n"
        "    let a = f64_sqrt(x * x + y * y);\n"
        "    let b = dec_to_f64(f64_to_dec(a)) + int_to_f64(f64_to_int(a));\n"
        "    return -(b / 2.0);\n"
        "}\n"
        "@noalloc fn f64_nan_checks(x: f64) -> int {\n"
        "    let nan = 0.0 / 0.0;\n"
        "    let score = 0;\n"
        "    if !(nan == nan) { score = score + 1; }\n"
        "    if nan != nan { score = score + 2; }\n"
        "    if !(nan < x) { score = score + 4; }\n"
        "    if !(nan <= x) { score = score + 8; }\n"
        "    if !(nan > x) { score = score + 16; }\n"
        "    if !(nan >= x) { score = score + 32; }\n"
        "    if -0.0 == 0.0 { score = score + 64; }\n"
        "    return score;\n"
        "}\n"
        "@noalloc fn weighted_sum(q: view<int>, p: view<dec>, w: view<f64>) -> f64 {\n"
        "    let n = len(q);\n"
        "    let i = 0;\n"
        "    let acc = 0.0;\n"
        "    while i < n {\n"
        "        acc = acc + dec_to_f64(dec_from_int(q[i]) * p[i]) * w[i];\n"
        "        i = i + 1;\n"
        "    }\n"
        "    return acc;\n"
        "}\n");

    const auto compiled = tavs::compile_source(sf);
    TAVS_EXPECT_TRUE(compiled.ok());
    tavs::NativeEngine jit;
    tavs::NativeCompileStats stats{};
    TAVS_EXPECT_TRUE(jit.compile_module(*compiled.module, &stats).ok());
    TAVS_EXPECT_TRUE(stats.platform_supported);
    TAVS_EXPECT_EQ(stats.functions_compiled, std::size_t{7});

    assert_vm_and_jit_agree(*compiled.module, jit, "fact", {tavs::Value::from_int(12)});
    assert_vm_and_jit_agree(*compiled.module, jit, "int_ops", {tavs::Value::from_int(17), tavs::Value::from_int(4)});
    assert_vm_and_jit_agree(*compiled.module, jit, "logic_short_circuit", {tavs::Value::from_int(0)});
    assert_vm_and_jit_agree(*compiled.module, jit, "logic_short_circuit", {tavs::Value::from_int(10)});
    assert_vm_and_jit_agree(
        *compiled.module,
        jit,
        "dec_ops",
        {tavs::Value::from_dec(123456), tavs::Value::from_dec(5000), tavs::Value::from_int(3)});
    assert_vm_and_jit_agree(
        *compiled.module,
        jit,
        "f64_ops",
        {tavs::Value::from_f64(3.0), tavs::Value::from_f64(4.0)});
    assert_vm_and_jit_agree(
        *compiled.module,
        jit,
        "f64_nan_checks",
        {tavs::Value::from_f64(1.0)});

    // Verify NaN check score == 127 (all 7 IEEE-754 checks true!)
    const auto nan_res = jit.call_function(
        *compiled.module, find_fn_index(*compiled.module, "f64_nan_checks"), {tavs::Value::from_f64(1.0)});
    TAVS_EXPECT_TRUE(nan_res.status.ok());
    TAVS_EXPECT_EQ(nan_res.return_value->as_int(), std::int64_t{127});

    // Borrowed views (non-empty AND empty)
    const std::vector<std::int64_t> q = {10, -5, 25};
    const std::vector<std::int64_t> p = {1005000, 2002500, 500000};
    const std::vector<double> w = {0.5, 1.5, 2.0};
    const std::vector<tavs::BorrowedViewDescriptor> views = {
        {tavs::ValueKind::ViewInt, q.data(), q.size(), 0, true},
        {tavs::ValueKind::ViewDec, p.data(), p.size(), 0, true},
        {tavs::ValueKind::ViewF64, w.data(), w.size(), 0, true},
    };
    const std::vector<tavs::Value> vargs = {
        tavs::Value::from_view(tavs::ViewHandle{tavs::ValueKind::ViewInt, 0, 0}),
        tavs::Value::from_view(tavs::ViewHandle{tavs::ValueKind::ViewDec, 1, 0}),
        tavs::Value::from_view(tavs::ViewHandle{tavs::ValueKind::ViewF64, 2, 0}),
    };
    assert_vm_and_jit_agree(*compiled.module, jit, "weighted_sum", vargs, views);

    // Empty views (null ptr + length 0)
    const std::vector<tavs::BorrowedViewDescriptor> empty_views = {
        {tavs::ValueKind::ViewInt, nullptr, 0, 0, true},
        {tavs::ValueKind::ViewDec, nullptr, 0, 0, true},
        {tavs::ValueKind::ViewF64, nullptr, 0, 0, true},
    };
    assert_vm_and_jit_agree(*compiled.module, jit, "weighted_sum", vargs, empty_views);
}

void test_native_jit_vs_vm_parity_runtime_traps() {
    if (!tavs::NativeEngine::is_supported()) {
        return;
    }

    const tavs::SourceFile sf(
        "jit_traps.tavs",
        "@noalloc fn add_i(a: int, b: int) -> int { return a + b; }\n"
        "@noalloc fn sub_i(a: int, b: int) -> int { return a - b; }\n"
        "@noalloc fn mul_i(a: int, b: int) -> int { return a * b; }\n"
        "@noalloc fn div_i(a: int, b: int) -> int { return a / b; }\n"
        "@noalloc fn mod_i(a: int, b: int) -> int { return a % b; }\n"
        "@noalloc fn neg_i(a: int) -> int { return -a; }\n"
        "@noalloc fn div_d(a: dec, b: dec) -> dec { return a / b; }\n"
        "@noalloc fn mul_d(a: dec, b: dec) -> dec { return a * b; }\n"
        "@noalloc fn rnd_d(a: dec, p: int) -> dec { return dec_round(a, p); }\n"
        "@noalloc fn f2i(x: f64) -> int { return f64_to_int(x); }\n"
        "@noalloc fn f2d(x: f64) -> dec { return f64_to_dec(x); }\n"
        "@noalloc fn read_v(v: view<int>, idx: int) -> int { return v[idx]; }\n"
        "@noalloc fn inf_rec(n: int) -> int { return 1 + inf_rec(n + 1); }\n"
        "@noalloc fn inf_loop() -> int { let i = 0; while true { i = i + 1; } return i; }\n");

    const auto compiled = tavs::compile_source(sf);
    TAVS_EXPECT_TRUE(compiled.ok());
    tavs::NativeEngine jit;
    TAVS_EXPECT_TRUE(jit.compile_module(*compiled.module).ok());

    constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();

    auto expect_both_fail = [&](const std::string& name,
                                const std::vector<tavs::Value>& args,
                                const std::vector<tavs::BorrowedViewDescriptor>& views = {},
                                const tavs::VmOptions& opts = {}) {
        const std::uint16_t idx = find_fn_index(*compiled.module, name);
        tavs::VM vm;
        tavs::test::OutputCapture out;
        const auto vm_r = vm.call_function(*compiled.module, idx, args, views, out.stream(), nullptr, opts);
        const auto jit_r = jit.call_function(*compiled.module, idx, args, views, opts);
        TAVS_EXPECT_TRUE(!vm_r.status.ok());
        TAVS_EXPECT_TRUE(!jit_r.status.ok());
    };

    expect_both_fail("add_i", {tavs::Value::from_int(kMax), tavs::Value::from_int(1)});
    expect_both_fail("sub_i", {tavs::Value::from_int(kMin), tavs::Value::from_int(1)});
    expect_both_fail("mul_i", {tavs::Value::from_int(kMax), tavs::Value::from_int(2)});
    expect_both_fail("div_i", {tavs::Value::from_int(10), tavs::Value::from_int(0)});
    expect_both_fail("div_i", {tavs::Value::from_int(kMin), tavs::Value::from_int(-1)});
    expect_both_fail("mod_i", {tavs::Value::from_int(10), tavs::Value::from_int(0)});
    expect_both_fail("mod_i", {tavs::Value::from_int(kMin), tavs::Value::from_int(-1)});
    expect_both_fail("neg_i", {tavs::Value::from_int(kMin)});
    expect_both_fail("div_d", {tavs::Value::from_dec(10000), tavs::Value::from_dec(0)});
    expect_both_fail("mul_d", {tavs::Value::from_dec(kMax), tavs::Value::from_dec(20000)});
    expect_both_fail("rnd_d", {tavs::Value::from_dec(12345), tavs::Value::from_int(5)});
    expect_both_fail("f2i", {tavs::Value::from_f64(std::numeric_limits<double>::quiet_NaN())});
    expect_both_fail("f2d", {tavs::Value::from_f64(std::numeric_limits<double>::infinity())});

    const std::vector<std::int64_t> arr = {1, 2, 3};
    const std::vector<tavs::BorrowedViewDescriptor> views = {
        {tavs::ValueKind::ViewInt, arr.data(), arr.size(), 0, true},
    };
    expect_both_fail("read_v",
                     {tavs::Value::from_view(tavs::ViewHandle{tavs::ValueKind::ViewInt, 0, 0}),
                      tavs::Value::from_int(-1)},
                     views);
    expect_both_fail("read_v",
                     {tavs::Value::from_view(tavs::ViewHandle{tavs::ValueKind::ViewInt, 0, 0}),
                      tavs::Value::from_int(3)},
                     views);

    tavs::VmOptions small_depth;
    small_depth.max_frame_depth = 16;
    expect_both_fail("inf_rec", {tavs::Value::from_int(0)}, {}, small_depth);

    tavs::VmOptions small_budget;
    small_budget.max_instructions = 500;
    expect_both_fail("inf_loop", {}, {}, small_budget);
}

void test_c_abi_lifecycle_safety_and_tbc_roundtrip() {
    uint32_t maj = 0, min_v = 0;
    tavs_abi_version(&maj, &min_v);
    TAVS_EXPECT_EQ(maj, TAVS_ABI_VERSION_MAJOR);
    TAVS_EXPECT_EQ(min_v, TAVS_ABI_VERSION_MINOR);

    tavs_runtime* rt = tavs_runtime_create();
    TAVS_EXPECT_TRUE(rt != nullptr);

    const std::filesystem::path portfolio =
        std::filesystem::path(TAVS_SOURCE_DIR) / "examples" / "finance" / "portfolio.tavs";

    tavs_module* mod = nullptr;
    TAVS_EXPECT_EQ(tavs_module_compile_file(rt, portfolio.string().c_str(), 1, &mod), TAVS_OK);
    TAVS_EXPECT_TRUE(mod != nullptr);

    // Save stripped .tbc v3.0 and reload in a fresh module handle (proving exports survive stripping!)
    const std::filesystem::path tbc_path =
        std::filesystem::temp_directory_path() / "tavs_c_abi_test_portfolio.tbc";
    TAVS_EXPECT_EQ(tavs_module_save_tbc_file(rt, mod, tbc_path.string().c_str(), 0), TAVS_OK);
    tavs_module_destroy(mod);
    mod = nullptr;

    TAVS_EXPECT_EQ(tavs_module_load_tbc_file(rt, tbc_path.string().c_str(), &mod), TAVS_OK);
    TAVS_EXPECT_TRUE(mod != nullptr);

    tavs_module_info info{};
    TAVS_EXPECT_EQ(tavs_module_get_info(mod, &info), TAVS_OK);
    TAVS_EXPECT_EQ(info.dec_scale, std::uint32_t{10000});
    TAVS_EXPECT_EQ(info.rounding_mode, TAVS_ROUNDING_HALF_EVEN);
    TAVS_EXPECT_EQ(info.export_count, std::uint32_t{3});
    TAVS_EXPECT_EQ(info.dependency_count, std::uint32_t{1});

    tavs_export_info exp0{};
    TAVS_EXPECT_EQ(tavs_module_get_export(mod, 0, &exp0), TAVS_OK);
    TAVS_EXPECT_TRUE(exp0.name != nullptr);
    TAVS_EXPECT_EQ(exp0.is_noalloc, std::uint32_t{1});

    // Internal non-exported helper `calc_fee` MUST NOT be callable across C ABI
    tavs_value dummy_out{};
    tavs_value two_dec[2]{};
    two_dec[0].kind = TAVS_VAL_DEC;
    two_dec[1].kind = TAVS_VAL_DEC;
    TAVS_EXPECT_EQ(
        tavs_call(rt, mod, "calc_fee", two_dec, 2, TAVS_EXEC_VM, &dummy_out),
        TAVS_ERR_NOT_FOUND);

    // Prepare aligned host buffers
    const std::vector<std::int64_t> qty = {100, -50};
    const std::vector<std::int64_t> entry = {1000000, 2000000}; // $100, $200
    const std::vector<std::int64_t> mark = {1050000, 1900000};  // $105, $190
    std::int64_t fee_rate = 0;
    TAVS_EXPECT_EQ(tavs_dec_parse("0.0010", &fee_rate), TAVS_OK);

    tavs_value args[4]{};
    args[0].kind = TAVS_VAL_VIEW_INT;
    args[0].as.view = {qty.data(), qty.size()};
    args[1].kind = TAVS_VAL_VIEW_DEC;
    args[1].as.view = {entry.data(), entry.size()};
    args[2].kind = TAVS_VAL_VIEW_DEC;
    args[2].as.view = {mark.data(), mark.size()};
    args[3].kind = TAVS_VAL_DEC;
    args[3].as.dec_raw = fee_rate;

    // Native mode before compile_native returns TAVS_ERR_NATIVE_UNSUPPORTED
    TAVS_EXPECT_EQ(
        tavs_call(rt, mod, "portfolio_net_pnl", args, 4, TAVS_EXEC_NATIVE, &dummy_out),
        TAVS_ERR_NATIVE_UNSUPPORTED);

    // AUTO mode falls back to VM cleanly
    tavs_value vm_res{};
    TAVS_EXPECT_EQ(
        tavs_call(rt, mod, "portfolio_net_pnl", args, 4, TAVS_EXEC_AUTO, &vm_res),
        TAVS_OK);
    tavs_profile prof{};
    TAVS_EXPECT_EQ(tavs_runtime_last_profile(rt, &prof), TAVS_OK);
    TAVS_EXPECT_EQ(prof.executed_native, std::uint32_t{0});
    TAVS_EXPECT_EQ(prof.vm_heap_allocations, std::uint64_t{0});

    // Compile native and verify AUTO switches to native with identical bit-for-bit result
    if (tavs_native_supported()) {
        TAVS_EXPECT_EQ(tavs_module_compile_native(rt, mod), TAVS_OK);
        tavs_value jit_res{};
        for (int rep = 0; rep < 200; ++rep) {
            TAVS_EXPECT_EQ(
                tavs_call(rt, mod, "portfolio_net_pnl", args, 4, TAVS_EXEC_AUTO, &jit_res),
                TAVS_OK);
            TAVS_EXPECT_EQ(jit_res.as.dec_raw, vm_res.as.dec_raw);
        }
        TAVS_EXPECT_EQ(tavs_runtime_last_profile(rt, &prof), TAVS_OK);
        TAVS_EXPECT_EQ(prof.executed_native, std::uint32_t{1});
        TAVS_EXPECT_EQ(prof.vm_heap_allocations, std::uint64_t{0});
    }

    // Safety checks: misaligned pointer, null pointer with non-zero length, wrong arg count, type mismatch
    alignas(8) char raw_buf[32] = {};
    tavs_value bad_align[4] = {args[0], args[1], args[2], args[3]};
    bad_align[0].as.view = {raw_buf + 1, 2}; // 1-byte misaligned!
    TAVS_EXPECT_EQ(
        tavs_call(rt, mod, "portfolio_net_pnl", bad_align, 4, TAVS_EXEC_VM, &dummy_out),
        TAVS_ERR_INVALID_ARGUMENT);

    tavs_value bad_null[4] = {args[0], args[1], args[2], args[3]};
    bad_null[0].as.view = {nullptr, 2};
    TAVS_EXPECT_EQ(
        tavs_call(rt, mod, "portfolio_net_pnl", bad_null, 4, TAVS_EXEC_VM, &dummy_out),
        TAVS_ERR_INVALID_ARGUMENT);

    TAVS_EXPECT_EQ(
        tavs_call(rt, mod, "portfolio_net_pnl", args, 3, TAVS_EXEC_VM, &dummy_out),
        TAVS_ERR_TYPE_MISMATCH);

    tavs_value bad_type[4] = {args[0], args[1], args[2], args[3]};
    bad_type[3].kind = TAVS_VAL_F64;
    TAVS_EXPECT_EQ(
        tavs_call(rt, mod, "portfolio_net_pnl", bad_type, 4, TAVS_EXEC_VM, &dummy_out),
        TAVS_ERR_TYPE_MISMATCH);

    // Format helper check
    char fbuf[32] = {};
    TAVS_EXPECT_EQ(tavs_dec_format(vm_res.as.dec_raw, fbuf, sizeof(fbuf)), TAVS_OK);
    // Gross: 100*(105-100) + (-50)*(190-200) = 500 + 500 = 1000
    // Fees: 0.1% of 10500 = 10.50, 0.1% of 9500 = 9.50 -> total fee = 20.00 -> net = 980.0000
    TAVS_EXPECT_EQ(std::string(fbuf), std::string("980.0000"));

    tavs_module_destroy(mod);
    tavs_runtime_destroy(rt);
    std::error_code ec;
    std::filesystem::remove(tbc_path, ec);
}

} // namespace

int main() {
    tavs::test::TestRunner runner;
    runner.add("native_jit_vs_vm_parity_valid_programs",
               test_native_jit_vs_vm_parity_valid_programs);
    runner.add("native_jit_vs_vm_parity_runtime_traps",
               test_native_jit_vs_vm_parity_runtime_traps);
    runner.add("c_abi_lifecycle_safety_and_tbc_roundtrip",
               test_c_abi_lifecycle_safety_and_tbc_roundtrip);
    return runner.run_all();
}

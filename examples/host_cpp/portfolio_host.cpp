#include "tavs_c.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

// Independent C++ fixed-point reference (pure host integer math, Half-to-Even)
// to verify Tavs VM and Native JIT outputs against an external implementation.
std::int64_t ref_round_half_even_div(std::int64_t a, std::int64_t b, std::int64_t scale) {
    // For values in this demo (|a|, |b| <= 1e8), |a*b| < 2^62 fits in int64_t.
    const std::int64_t prod = a * b;
    const bool neg = prod < 0;
    const std::uint64_t mag = neg ? static_cast<std::uint64_t>(-prod) : static_cast<std::uint64_t>(prod);
    const std::uint64_t d = static_cast<std::uint64_t>(scale);
    std::uint64_t q = mag / d;
    const std::uint64_t r = mag % d;
    const std::uint64_t half = d / 2;
    if (r > half || (r == half && (q & 1ULL) != 0)) {
        ++q;
    }
    return neg ? -static_cast<std::int64_t>(q) : static_cast<std::int64_t>(q);
}

std::int64_t ref_round_to_2dp(std::int64_t raw4) {
    const bool neg = raw4 < 0;
    const std::uint64_t mag = neg ? static_cast<std::uint64_t>(-raw4) : static_cast<std::uint64_t>(raw4);
    std::uint64_t q = mag / 100ULL;
    const std::uint64_t r = mag % 100ULL;
    if (r > 50ULL || (r == 50ULL && (q & 1ULL) != 0)) {
        ++q;
    }
    const std::int64_t res = static_cast<std::int64_t>(q * 100ULL);
    return neg ? -res : res;
}

std::int64_t cpp_ref_portfolio_net_pnl(const std::vector<std::int64_t>& qty,
                                       const std::vector<std::int64_t>& entry,
                                       const std::vector<std::int64_t>& mark,
                                       std::int64_t fee_rate) {
    std::int64_t total = 0;
    for (std::size_t i = 0; i < qty.size(); ++i) {
        const std::int64_t q_dec = qty[i] * TAVS_DEC_SCALE;
        const std::int64_t gross = ref_round_half_even_div(q_dec, mark[i] - entry[i], TAVS_DEC_SCALE);
        std::int64_t notional = ref_round_half_even_div(q_dec, mark[i], TAVS_DEC_SCALE);
        if (notional < 0) notional = -notional;
        const std::int64_t raw_fee = ref_round_half_even_div(notional, fee_rate, TAVS_DEC_SCALE);
        const std::int64_t fee = ref_round_to_2dp(raw_fee);
        total += gross - fee;
    }
    return total;
}

double cpp_ref_volatility(const std::vector<double>& returns) {
    const std::size_t n = returns.size();
    if (n < 2) return 0.0;
    double sum = 0.0;
    for (double r : returns) sum += r;
    const double mean = sum / static_cast<double>(n);
    double sq = 0.0;
    for (double r : returns) {
        const double d = r - mean;
        sq += d * d;
    }
    return std::sqrt(sq / static_cast<double>(n - 1));
}

} // namespace

int main(int argc, char** argv) {
    const std::string module_path =
        (argc > 1) ? std::string(argv[1])
                   : (std::string(TAVS_SOURCE_DIR) + "/examples/finance/portfolio.tavs");

    uint32_t abi_maj = 0, abi_min = 0;
    tavs_abi_version(&abi_maj, &abi_min);
    std::cout << "Tavs C++ Host Financial Integration Demo\n"
              << "  C ABI version:    " << abi_maj << "." << abi_min << "\n"
              << "  Native x64 JIT:   " << (tavs_native_supported() ? "available" : "unavailable") << "\n"
              << "  Module source:    " << module_path << "\n\n";

    tavs_runtime* rt = tavs_runtime_create();
    if (!rt) {
        std::cerr << "error: failed to create tavs_runtime\n";
        return 1;
    }

    tavs_module* mod = nullptr;
    if (tavs_module_compile_file(rt, module_path.c_str(), /*optimize=*/1, &mod) != TAVS_OK) {
        std::cerr << "compile error: " << tavs_runtime_last_error(rt) << "\n";
        tavs_runtime_destroy(rt);
        return 1;
    }

    const auto jit_t0 = Clock::now();
    if (tavs_native_supported()) {
        if (tavs_module_compile_native(rt, mod) != TAVS_OK) {
            std::cerr << "native compile error: " << tavs_runtime_last_error(rt) << "\n";
            tavs_module_destroy(mod);
            tavs_runtime_destroy(rt);
            return 1;
        }
    }
    const double jit_compile_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - jit_t0).count();

    tavs_module_info info{};
    tavs_module_get_info(mod, &info);
    std::cout << "Loaded module metadata:\n"
              << "  compiler_version: " << info.compiler_version << "\n"
              << "  dec_scale:        " << info.dec_scale << " (4 fractional digits, Half-to-Even)\n"
              << "  dependencies:     " << info.dependency_count << "\n"
              << "  exports:          " << info.export_count << "\n"
              << "  native compiled:  " << info.native_functions_compiled
              << " function(s), " << info.native_code_bytes << " bytes ("
              << std::fixed << std::setprecision(3) << jit_compile_ms << " ms)\n\n";

    // Build deterministic 100,000-position host-owned portfolio buffers (zero copy into Tavs!)
    constexpr std::size_t kPositions = 100000;
    std::vector<std::int64_t> qty(kPositions);
    std::vector<std::int64_t> entry(kPositions);
    std::vector<std::int64_t> mark(kPositions);
    std::vector<double> returns(kPositions);

    for (std::size_t i = 0; i < kPositions; ++i) {
        const std::int64_t sign = (i % 5 == 0) ? -1 : 1; // mix of long and short positions
        qty[i] = sign * static_cast<std::int64_t>(10 + (i % 250));
        entry[i] = static_cast<std::int64_t>(250000 + (i % 4000) * 125); // $25.0000 .. $524.8750
        const std::int64_t delta = static_cast<std::int64_t>((i % 41) - 19) * 375;
        mark[i] = entry[i] + delta;
        returns[i] = static_cast<double>(delta) / static_cast<double>(entry[i]);
    }

    std::int64_t fee_rate = 0;
    tavs_dec_parse("0.0005", &fee_rate); // 5 bps (0.05%)

    // 1. C++ Reference
    const auto ref_t0 = Clock::now();
    const std::int64_t ref_pnl = cpp_ref_portfolio_net_pnl(qty, entry, mark, fee_rate);
    const double ref_pnl_ms = std::chrono::duration<double, std::milli>(Clock::now() - ref_t0).count();

    const auto ref_v0 = Clock::now();
    const double ref_vol = cpp_ref_volatility(returns);
    const double ref_vol_ms = std::chrono::duration<double, std::milli>(Clock::now() - ref_v0).count();

    // Prepare zero-copy borrowed view arguments (pointer + length only, 0 bytes copied)
    tavs_value pnl_args[4]{};
    pnl_args[0].kind = TAVS_VAL_VIEW_INT;
    pnl_args[0].as.view = {qty.data(), qty.size()};
    pnl_args[1].kind = TAVS_VAL_VIEW_DEC;
    pnl_args[1].as.view = {entry.data(), entry.size()};
    pnl_args[2].kind = TAVS_VAL_VIEW_DEC;
    pnl_args[2].as.view = {mark.data(), mark.size()};
    pnl_args[3].kind = TAVS_VAL_DEC;
    pnl_args[3].as.dec_raw = fee_rate;

    tavs_value vol_args[1]{};
    vol_args[0].kind = TAVS_VAL_VIEW_F64;
    vol_args[0].as.view = {returns.data(), returns.size()};

    // 2. Tavs Bytecode VM
    tavs_value vm_pnl{};
    const auto vm_t0 = Clock::now();
    if (tavs_call(rt, mod, "portfolio_net_pnl", pnl_args, 4, TAVS_EXEC_VM, &vm_pnl) != TAVS_OK) {
        std::cerr << "VM error: " << tavs_runtime_last_error(rt) << "\n";
        return 1;
    }
    const double vm_pnl_ms = std::chrono::duration<double, std::milli>(Clock::now() - vm_t0).count();
    tavs_profile vm_pnl_prof{};
    tavs_runtime_last_profile(rt, &vm_pnl_prof);

    tavs_value vm_vol{};
    const auto vm_v0 = Clock::now();
    if (tavs_call(rt, mod, "portfolio_return_volatility", vol_args, 1, TAVS_EXEC_VM, &vm_vol) != TAVS_OK) {
        std::cerr << "VM vol error: " << tavs_runtime_last_error(rt) << "\n";
        return 1;
    }
    const double vm_vol_ms = std::chrono::duration<double, std::milli>(Clock::now() - vm_v0).count();

    // 3. Tavs Native x86-64 JIT (when supported on host CPU)
    const bool has_native = (tavs_native_supported() != 0);
    tavs_value jit_pnl{};
    tavs_profile jit_pnl_prof{};
    double jit_pnl_ms = 0.0;
    tavs_value jit_vol{};
    double jit_vol_ms = 0.0;

    if (has_native) {
        const auto jit_p0 = Clock::now();
        if (tavs_call(rt, mod, "portfolio_net_pnl", pnl_args, 4, TAVS_EXEC_NATIVE, &jit_pnl) != TAVS_OK) {
            std::cerr << "Native JIT error: " << tavs_runtime_last_error(rt) << "\n";
            return 1;
        }
        jit_pnl_ms = std::chrono::duration<double, std::milli>(Clock::now() - jit_p0).count();
        tavs_runtime_last_profile(rt, &jit_pnl_prof);

        const auto jit_v0 = Clock::now();
        if (tavs_call(rt, mod, "portfolio_return_volatility", vol_args, 1, TAVS_EXEC_NATIVE, &jit_vol) != TAVS_OK) {
            std::cerr << "Native JIT vol error: " << tavs_runtime_last_error(rt) << "\n";
            return 1;
        }
        jit_vol_ms = std::chrono::duration<double, std::milli>(Clock::now() - jit_v0).count();
    }

    char ref_buf[64], vm_buf[64], jit_buf[64];
    tavs_dec_format(ref_pnl, ref_buf, sizeof(ref_buf));
    tavs_dec_format(vm_pnl.as.dec_raw, vm_buf, sizeof(vm_buf));
    if (has_native) {
        tavs_dec_format(jit_pnl.as.dec_raw, jit_buf, sizeof(jit_buf));
    }

    const bool pnl_exact = (ref_pnl == vm_pnl.as.dec_raw) &&
                           (!has_native || ref_pnl == jit_pnl.as.dec_raw);
    const bool vol_exact = (std::fabs(ref_vol - vm_vol.as.f64) < 1e-12) &&
                           (!has_native || std::fabs(ref_vol - jit_vol.as.f64) < 1e-12);

    std::cout << "Portfolio Net P&L (" << kPositions << " positions, 0 bytes copied):\n"
              << "  C++ reference:    $" << ref_buf << " (" << ref_pnl_ms << " ms)\n"
              << "  Tavs Bytecode VM: $" << vm_buf << " (" << vm_pnl_ms << " ms, "
              << "vm_allocs=" << vm_pnl_prof.vm_heap_allocations
              << ", views=" << vm_pnl_prof.borrowed_views_bound << ")\n";
    if (has_native) {
        std::cout << "  Tavs Native JIT:  $" << jit_buf << " (" << jit_pnl_ms << " ms, "
                  << "vm_allocs=" << jit_pnl_prof.vm_heap_allocations
                  << ", views=" << jit_pnl_prof.borrowed_views_bound << ")\n";
    } else {
        std::cout << "  Tavs Native JIT:  (skipped: x86-64 JIT unavailable on this CPU)\n";
    }
    std::cout << "  Parity check:     " << (pnl_exact ? "EXACT BIT-FOR-BIT MATCH" : "MISMATCH") << "\n\n";

    std::cout << std::setprecision(10)
              << "Return Volatility (" << kPositions << " f64 returns, 0 bytes copied):\n"
              << "  C++ reference:    " << ref_vol << " (" << std::setprecision(3) << ref_vol_ms << " ms)\n"
              << "  Tavs Bytecode VM: " << std::setprecision(10) << vm_vol.as.f64
              << " (" << std::setprecision(3) << vm_vol_ms << " ms)\n";
    if (has_native) {
        std::cout << "  Tavs Native JIT:  " << std::setprecision(10) << jit_vol.as.f64
                  << " (" << std::setprecision(3) << jit_vol_ms << " ms)\n";
    }
    std::cout << "  Parity check:     " << (vol_exact ? "EXACT MATCH" : "MISMATCH") << "\n";

    tavs_module_destroy(mod);
    tavs_runtime_destroy(rt);
    return (pnl_exact && vol_exact) ? 0 : 1;
}

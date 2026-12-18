#include "tavs_c.h"
#include "vm/decimal_math.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

struct Stats {
    double median_ms = 0.0;
    double min_ms = 0.0;
    double max_ms = 0.0;
};

template <typename Fn>
Stats measure(Fn&& fn, int warmup, int reps) {
    for (int i = 0; i < warmup; ++i) {
        fn();
    }
    std::vector<double> samples;
    samples.reserve(static_cast<std::size_t>(reps));
    for (int i = 0; i < reps; ++i) {
        const auto t0 = Clock::now();
        fn();
        const auto t1 = Clock::now();
        samples.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
    }
    std::sort(samples.begin(), samples.end());
    return Stats{
        samples[samples.size() / 2],
        samples.front(),
        samples.back(),
    };
}

// Checked C++ reference matching Tavs's exact fixed-point dec (128-bit Half-to-Even) semantics.
std::int64_t cpp_checked_portfolio_pnl(const std::vector<std::int64_t>& qty,
                                       const std::vector<std::int64_t>& entry,
                                       const std::vector<std::int64_t>& mark,
                                       std::int64_t fee_rate) {
    std::int64_t total = 0;
    for (std::size_t i = 0; i < qty.size(); ++i) {
        const auto q = tavs::dec_from_int(qty[i]);
        const auto diff = tavs::dec_sub(mark[i], entry[i]);
        const auto gross = tavs::dec_mul(q.value, diff.value);
        const auto notional = tavs::dec_mul(q.value, mark[i]);
        const auto abs_notional = tavs::dec_abs(notional.value);
        const auto raw_fee = tavs::dec_mul(abs_notional.value, fee_rate);
        const auto fee = tavs::dec_round(raw_fee.value, 2);
        const auto net = tavs::dec_sub(gross.value, fee.value);
        total = tavs::dec_add(total, net.value).value;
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

double cpp_ref_vwap(const std::vector<std::int64_t>& qty, const std::vector<double>& prices) {
    double pv = 0.0;
    double tv = 0.0;
    for (std::size_t i = 0; i < qty.size(); ++i) {
        const std::int64_t aq = qty[i] < 0 ? -qty[i] : qty[i];
        const double fq = static_cast<double>(aq);
        pv += fq * prices[i];
        tv += fq;
    }
    return tv == 0.0 ? 0.0 : pv / tv;
}

} // namespace

int main() {
    const std::string module_path =
        std::string(TAVS_SOURCE_DIR) + "/examples/finance/portfolio.tavs";

    constexpr std::size_t kN = 100000;
    std::vector<std::int64_t> qty(kN);
    std::vector<std::int64_t> entry(kN);
    std::vector<std::int64_t> mark(kN);
    std::vector<double> returns(kN);
    std::vector<double> prices_f64(kN);

    for (std::size_t i = 0; i < kN; ++i) {
        const std::int64_t sign = (i % 5 == 0) ? -1 : 1;
        qty[i] = sign * static_cast<std::int64_t>(10 + (i % 250));
        entry[i] = static_cast<std::int64_t>(250000 + (i % 4000) * 125);
        const std::int64_t delta = static_cast<std::int64_t>((i % 41) - 19) * 375;
        mark[i] = entry[i] + delta;
        returns[i] = static_cast<double>(delta) / static_cast<double>(entry[i]);
        prices_f64[i] = static_cast<double>(mark[i]) / 10000.0;
    }

    std::int64_t fee_rate = 0;
    tavs_dec_parse("0.0005", &fee_rate);

    tavs_runtime* rt = tavs_runtime_create();
    tavs_module* mod = nullptr;

    const auto c_t0 = Clock::now();
    if (tavs_module_compile_file(rt, module_path.c_str(), 1, &mod) != TAVS_OK) {
        std::cerr << "compile failed: " << tavs_runtime_last_error(rt) << "\n";
        return 1;
    }
    const double front_compile_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - c_t0).count();

    const auto j_t0 = Clock::now();
    if (tavs_module_compile_native(rt, mod) != TAVS_OK) {
        std::cerr << "jit compile failed: " << tavs_runtime_last_error(rt) << "\n";
        return 1;
    }
    const double jit_compile_ms =
        std::chrono::duration<double, std::milli>(Clock::now() - j_t0).count();

    tavs_module_info info{};
    tavs_module_get_info(mod, &info);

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

    tavs_value vwap_args[2]{};
    vwap_args[0].kind = TAVS_VAL_VIEW_INT;
    vwap_args[0].as.view = {qty.data(), qty.size()};
    vwap_args[1].kind = TAVS_VAL_VIEW_F64;
    vwap_args[1].as.view = {prices_f64.data(), prices_f64.size()};

    // Measure pure C++ copy baseline (3 x 800 KB = 2.4 MB copy) to contrast with 0-copy views
    std::vector<std::int64_t> copy_q, copy_e, copy_m;
    const Stats copy_stats = measure(
        [&]() {
            copy_q = qty;
            copy_e = entry;
            copy_m = mark;
        },
        3,
        15);

    volatile std::int64_t sink_i64 = 0;
    volatile double sink_f64 = 0.0;

    // 1. portfolio_net_pnl
    std::int64_t ref_pnl = 0;
    const Stats ref_pnl_s = measure(
        [&]() {
            ref_pnl = cpp_checked_portfolio_pnl(qty, entry, mark, fee_rate);
            sink_i64 = ref_pnl;
        },
        3,
        15);

    tavs_value vm_pnl{};
    const Stats vm_pnl_s = measure(
        [&]() {
            tavs_call(rt, mod, "portfolio_net_pnl", pnl_args, 4, TAVS_EXEC_VM, &vm_pnl);
            sink_i64 = vm_pnl.as.dec_raw;
        },
        2,
        11);
    tavs_profile vm_pnl_p{};
    tavs_runtime_last_profile(rt, &vm_pnl_p);

    tavs_value jit_pnl{};
    const Stats jit_pnl_s = measure(
        [&]() {
            tavs_call(rt, mod, "portfolio_net_pnl", pnl_args, 4, TAVS_EXEC_NATIVE, &jit_pnl);
            sink_i64 = jit_pnl.as.dec_raw;
        },
        3,
        25);
    tavs_profile jit_pnl_p{};
    tavs_runtime_last_profile(rt, &jit_pnl_p);

    // 2. portfolio_return_volatility
    double ref_vol = 0.0;
    const Stats ref_vol_s = measure(
        [&]() {
            ref_vol = cpp_ref_volatility(returns);
            sink_f64 = ref_vol;
        },
        3,
        25);

    tavs_value vm_vol{};
    const Stats vm_vol_s = measure(
        [&]() {
            tavs_call(rt, mod, "portfolio_return_volatility", vol_args, 1, TAVS_EXEC_VM, &vm_vol);
            sink_f64 = vm_vol.as.f64;
        },
        2,
        11);

    tavs_value jit_vol{};
    const Stats jit_vol_s = measure(
        [&]() {
            tavs_call(rt, mod, "portfolio_return_volatility", vol_args, 1, TAVS_EXEC_NATIVE, &jit_vol);
            sink_f64 = jit_vol.as.f64;
        },
        3,
        25);

    // 3. portfolio_vwap_f64
    double ref_vwap = 0.0;
    const Stats ref_vwap_s = measure(
        [&]() {
            ref_vwap = cpp_ref_vwap(qty, prices_f64);
            sink_f64 = ref_vwap;
        },
        3,
        25);

    tavs_value vm_vwap{};
    const Stats vm_vwap_s = measure(
        [&]() {
            tavs_call(rt, mod, "portfolio_vwap_f64", vwap_args, 2, TAVS_EXEC_VM, &vm_vwap);
            sink_f64 = vm_vwap.as.f64;
        },
        2,
        11);

    tavs_value jit_vwap{};
    const Stats jit_vwap_s = measure(
        [&]() {
            tavs_call(rt, mod, "portfolio_vwap_f64", vwap_args, 2, TAVS_EXEC_NATIVE, &jit_vwap);
            sink_f64 = jit_vwap.as.f64;
        },
        3,
        25);

    // Verify exact parity before printing timings
    if (ref_pnl != vm_pnl.as.dec_raw || ref_pnl != jit_pnl.as.dec_raw) {
        std::cerr << "ERROR: portfolio_net_pnl mismatch!\n";
        return 1;
    }
    if (std::fabs(ref_vol - vm_vol.as.f64) > 1e-12 || std::fabs(ref_vol - jit_vol.as.f64) > 1e-12) {
        std::cerr << "ERROR: portfolio_return_volatility mismatch!\n";
        return 1;
    }
    if (std::fabs(ref_vwap - vm_vwap.as.f64) > 1e-10 || std::fabs(ref_vwap - jit_vwap.as.f64) > 1e-10) {
        std::cerr << "ERROR: portfolio_vwap_f64 mismatch!\n";
        return 1;
    }

    char pnl_buf[64];
    tavs_dec_format(ref_pnl, pnl_buf, sizeof(pnl_buf));

    std::cout << std::fixed << std::setprecision(3);
    std::cout << "=== Tavs v3.0 Financial Computing Benchmark (N=" << kN << ") ===\n";
    std::cout << "Frontend compile + verify (multi-file): " << front_compile_ms << " ms\n";
    std::cout << "Native x86-64 JIT compile (" << info.native_functions_compiled
              << " fns, " << info.native_code_bytes << " B): " << jit_compile_ms << " ms\n";
    std::cout << "Avoided 2.4 MB buffer copy baseline:    median " << copy_stats.median_ms
              << " ms (min " << copy_stats.min_ms << ", max " << copy_stats.max_ms << ")\n\n";

    auto print_row = [](const char* label, const Stats& s) {
        std::cout << "  " << std::left << std::setw(26) << label
                  << "median " << std::right << std::setw(8) << s.median_ms << " ms"
                  << "  (min " << std::setw(7) << s.min_ms
                  << ", max " << std::setw(7) << s.max_ms << ")\n";
    };

    std::cout << "Workload 1: portfolio_net_pnl (100k positions, dec scale 4, Half-to-Even) -> $" << pnl_buf << "\n";
    print_row("C++ Checked Reference", ref_pnl_s);
    print_row("Tavs Bytecode VM", vm_pnl_s);
    print_row("Tavs Native x86-64 JIT", jit_pnl_s);
    std::cout << "  VM allocs=" << vm_pnl_p.vm_heap_allocations
              << ", JIT allocs=" << jit_pnl_p.vm_heap_allocations
              << " | JIT speedup vs VM: " << (vm_pnl_s.median_ms / jit_pnl_s.median_ms) << "x"
              << " | JIT/C++ ratio: " << (jit_pnl_s.median_ms / ref_pnl_s.median_ms) << "x\n\n";

    std::cout << "Workload 2: portfolio_return_volatility (100k f64 returns) -> "
              << std::setprecision(10) << ref_vol << std::setprecision(3) << "\n";
    print_row("C++ Reference", ref_vol_s);
    print_row("Tavs Bytecode VM", vm_vol_s);
    print_row("Tavs Native x86-64 JIT", jit_vol_s);
    std::cout << "  JIT speedup vs VM: " << (vm_vol_s.median_ms / jit_vol_s.median_ms) << "x"
              << " | JIT/C++ ratio: " << (jit_vol_s.median_ms / ref_vol_s.median_ms) << "x\n\n";

    std::cout << "Workload 3: portfolio_vwap_f64 (100k int + f64) -> "
              << std::setprecision(6) << ref_vwap << std::setprecision(3) << "\n";
    print_row("C++ Reference", ref_vwap_s);
    print_row("Tavs Bytecode VM", vm_vwap_s);
    print_row("Tavs Native x86-64 JIT", jit_vwap_s);
    std::cout << "  JIT speedup vs VM: " << (vm_vwap_s.median_ms / jit_vwap_s.median_ms) << "x"
              << " | JIT/C++ ratio: " << (jit_vwap_s.median_ms / ref_vwap_s.median_ms) << "x\n";

    (void)sink_i64;
    (void)sink_f64;
    tavs_module_destroy(mod);
    tavs_runtime_destroy(rt);
    return 0;
}

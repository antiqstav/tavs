#include "bytecode/serializer.hpp"
#include "bytecode/verifier.hpp"
#include "common/source.hpp"
#include "frontend/compiler.hpp"
#include "vm/vm.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

struct Workload {
    std::string name;
    std::string file;
    std::string expected_output;
    int compile_reps = 200;
    int load_reps = 500;
    int exec_reps = 7;
};

struct Stats {
    double median_ms = 0.0;
    double min_ms = 0.0;
    double max_ms = 0.0;
};

Stats summarize(std::vector<double> samples) {
    std::sort(samples.begin(), samples.end());
    const std::size_t n = samples.size();
    const double median = (n % 2 == 1)
                              ? samples[n / 2]
                              : 0.5 * (samples[n / 2 - 1] + samples[n / 2]);
    return Stats{median, samples.front(), samples.back()};
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        std::cerr << "error: cannot open benchmark '" << path.string() << "'\n";
        std::exit(1);
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    return buf.str();
}

} // namespace

int main() {
    const std::filesystem::path bench_dir(TAVS_SOURCE_DIR "/benchmarks");
    const std::vector<Workload> workloads = {
        {"sum_loop (1..1,000,000)",   "sum_loop.tavs",     "500000500000\n", 200, 500, 7},
        {"count_primes (<= 10,000)",  "count_primes.tavs", "1229\n",         200, 500, 7},
        {"fib_iter (28 x 5,000)",     "fib_iter.tavs",     "1589055000\n",   200, 500, 7},
        {"fib_rec (fib(28))",         "fib_rec.tavs",      "317811\n",       200, 500, 7},
        {"array_and_gc (40 x 100)",   "array_and_gc.tavs", "200000\n",       200, 500, 7},
    };

    std::cout << "| Workload | Compile median (ms) | Load+Verify median (ms) | VM Exec median (ms) | VM Min-Max (ms) | Instructions | M ops/s | GC runs / max pause (ms) |\n"
              << "|---|---:|---:|---:|---:|---:|---:|---:|\n";

    for (const Workload& wl : workloads) {
        const std::string text = read_file(bench_dir / wl.file);
        const tavs::SourceFile source(wl.file, text);

        // 1. Measure compilation (lex + parse + check + compile)
        std::vector<double> compile_samples;
        compile_samples.reserve(static_cast<std::size_t>(wl.compile_reps));
        tavs::Module compiled_mod;
        for (int i = 0; i < wl.compile_reps; ++i) {
            const auto t0 = Clock::now();
            const auto res = tavs::compile_source(source);
            const auto t1 = Clock::now();
            if (!res.ok()) {
                std::cerr << "compile failed for " << wl.name << '\n';
                return 1;
            }
            if (i == 0) {
                compiled_mod = *res.module;
            }
            compile_samples.push_back(
                std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        // Serialize once outside timed load/verify loop
        const auto serialized = tavs::serialize_module(compiled_mod);
        if (!serialized.ok()) {
            std::cerr << "serialize failed for " << wl.name << '\n';
            return 1;
        }

        // 2. Measure load + verify (deserialize .tbc + CFG verify)
        std::vector<double> load_samples;
        load_samples.reserve(static_cast<std::size_t>(wl.load_reps));
        tavs::Module loaded_mod;
        for (int i = 0; i < wl.load_reps; ++i) {
            const auto t0 = Clock::now();
            const auto dec = tavs::deserialize_module(*serialized.bytes);
            const auto ver = dec.ok() ? tavs::verify_module(*dec.module) : tavs::Status::fail(tavs::ErrorCategory::BytecodeValidation, "decode failed");
            const auto t1 = Clock::now();
            if (!ver.ok()) {
                std::cerr << "load/verify failed for " << wl.name << '\n';
                return 1;
            }
            if (i == 0) {
                loaded_mod = *dec.module;
            }
            load_samples.push_back(
                std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        // 3. Warmup + measure pure VM execution (no trace, no terminal I/O; verify checksum outside timer)
        tavs::VM vm;
        {
            std::ostringstream warmup_out;
            const auto st = vm.run(loaded_mod, warmup_out);
            if (!st.ok() || warmup_out.str() != wl.expected_output) {
                std::cerr << "warmup checksum mismatch for " << wl.name
                          << " (got: " << warmup_out.str() << ")\n";
                return 1;
            }
        }

        std::vector<double> exec_samples;
        exec_samples.reserve(static_cast<std::size_t>(wl.exec_reps));
        std::uint64_t inst_count = 0;
        tavs::GcStats last_gc{};
        for (int i = 0; i < wl.exec_reps; ++i) {
            std::ostringstream out;
            const auto t0 = Clock::now();
            const auto st = vm.run(loaded_mod, out);
            const auto t1 = Clock::now();

            // Verify checksum OUTSIDE the timed region.
            if (!st.ok() || out.str() != wl.expected_output) {
                std::cerr << "exec checksum mismatch for " << wl.name << '\n';
                return 1;
            }
            inst_count = vm.instructions_executed();
            last_gc = vm.gc_stats();
            exec_samples.push_back(
                std::chrono::duration<double, std::milli>(t1 - t0).count());
        }

        const Stats c_stats = summarize(compile_samples);
        const Stats l_stats = summarize(load_samples);
        const Stats e_stats = summarize(exec_samples);
        const double mops = (e_stats.median_ms > 0.0)
                                ? (static_cast<double>(inst_count) / (e_stats.median_ms * 1000.0))
                                : 0.0;

        std::cout << "| " << wl.name
                  << " | " << std::fixed << std::setprecision(4) << c_stats.median_ms
                  << " | " << std::fixed << std::setprecision(4) << l_stats.median_ms
                  << " | " << std::fixed << std::setprecision(2) << e_stats.median_ms
                  << " | " << std::fixed << std::setprecision(2) << e_stats.min_ms
                  << " - " << std::fixed << std::setprecision(2) << e_stats.max_ms
                  << " | " << inst_count
                  << " | " << std::fixed << std::setprecision(2) << mops
                  << " | " << last_gc.total_collections << " / "
                  << std::fixed << std::setprecision(3) << last_gc.max_pause_ms
                  << " |\n";
    }

    return 0;
}

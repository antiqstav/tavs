#pragma once

#include "bytecode/module.hpp"
#include "common/diagnostic.hpp"
#include "vm/value.hpp"
#include "vm/vm.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace tavs {

struct NativeCompileStats {
    bool platform_supported = false;
    std::size_t functions_compiled = 0;
    std::size_t functions_skipped = 0;
    std::size_t total_machine_code_bytes = 0;
};

// Direct in-memory x86-64 native machine-code backend (W^X JIT) for verified
// numeric Tavs functions (int, dec, f64, bool, view<int|dec|f64>, unit).
// Preserves checked overflow, division-by-zero, bounds checks, IEEE Half-to-Even
// decimal arithmetic, call depth limits, and instruction budgets.
class NativeEngine {
public:
    NativeEngine();
    ~NativeEngine();

    NativeEngine(const NativeEngine&) = delete;
    NativeEngine& operator=(const NativeEngine&) = delete;
    NativeEngine(NativeEngine&&) noexcept;
    NativeEngine& operator=(NativeEngine&&) noexcept;

    [[nodiscard]] static bool is_supported() noexcept;

    // Compiles all JIT-eligible functions of a verified Module into W^X x86-64 code.
    [[nodiscard]] Status compile_module(const Module& module,
                                        NativeCompileStats* stats_out = nullptr);

    [[nodiscard]] bool has_function(std::size_t fn_index) const noexcept;
    [[nodiscard]] bool has_function(std::string_view name) const noexcept;
    [[nodiscard]] const NativeCompileStats& stats() const noexcept;

    // Executes a native-compiled function with zero VM heap allocations.
    [[nodiscard]] HostCallResult call_function(
        const Module& module,
        std::size_t fn_index,
        const std::vector<Value>& args,
        const std::vector<BorrowedViewDescriptor>& views = {},
        const VmOptions& options = {}) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace tavs

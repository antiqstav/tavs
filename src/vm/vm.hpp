#pragma once

#include "bytecode/chunk.hpp"
#include "bytecode/module.hpp"
#include "common/diagnostic.hpp"
#include "vm/heap.hpp"
#include "vm/value.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <ostream>
#include <vector>

namespace tavs {

struct VmOptions {
    std::size_t max_frame_depth = 1024;
    std::optional<std::uint64_t> max_instructions = std::nullopt;
    bool gc_stress_mode = false;
};

struct DebugFrameView {
    std::uint16_t function_index = 0;
    std::size_t ip = 0;
    std::size_t current_inst_offset = 0;
    std::size_t stack_base = 0;
    std::size_t locals_base = 0;
    std::size_t local_count = 0;
};

struct DebugSnapshot {
    const Module& module;
    const std::vector<DebugFrameView>& frames;
    const std::vector<Value>& stack;
    const std::vector<Value>& locals_values;
    const std::vector<std::uint8_t>& locals_init;
    const GcStats& gc_stats;
    std::size_t current_function_index = 0;
    std::size_t current_offset = 0;
};

enum class DebugAction {
    Continue,
    Abort,
};

using DebugHook = std::function<DebugAction(const DebugSnapshot&)>;

// Stack-based bytecode interpreter with explicit call frames, a flat pre-allocated
// locals pool (zero heap allocations per CALL), managed Heap/GC, and debugger hook.
class VM {
public:
    VM();

    // Executes a compiled Module starting at module.entry_function.
    [[nodiscard]] Status run(const Module& module,
                             std::ostream& out,
                             std::ostream* trace = nullptr,
                             VmOptions options = {},
                             DebugHook debug_hook = nullptr);

    // Convenience overload for single-chunk execution (wraps in an entry Module).
    [[nodiscard]] Status run(const Chunk& chunk,
                             std::ostream& out,
                             std::ostream* trace = nullptr,
                             VmOptions options = {});

    [[nodiscard]] std::size_t peak_stack_depth() const noexcept { return peak_stack_depth_; }
    [[nodiscard]] std::size_t peak_frame_depth() const noexcept { return peak_frame_depth_; }
    [[nodiscard]] std::uint64_t instructions_executed() const noexcept {
        return instructions_executed_;
    }
    [[nodiscard]] const GcStats& gc_stats() const noexcept { return heap_.stats(); }

private:
    void trace_roots(Heap& heap);

    Heap heap_;
    std::vector<Value> stack_;
    // Flat locals pool indexed by [frame.locals_base + slot]; avoids per-CALL allocations.
    std::vector<Value> locals_values_;
    std::vector<std::uint8_t> locals_init_;
    std::vector<DebugFrameView> frames_;
    std::size_t peak_stack_depth_ = 0;
    std::size_t peak_frame_depth_ = 0;
    std::uint64_t instructions_executed_ = 0;
};

} // namespace tavs

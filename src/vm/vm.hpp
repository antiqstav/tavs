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

// Host-owned contiguous buffer descriptor bound for the duration of a single host call.
// Never freed by Tavs GC; invalidated immediately when the host call finishes.
struct BorrowedViewDescriptor {
    ValueKind kind = ValueKind::ViewInt;
    const void* data = nullptr;
    std::size_t length = 0;
    std::uint64_t call_epoch = 0;
    bool alive = false;
};

struct VmProfile {
    std::uint64_t instructions_executed = 0;
    std::uint64_t vm_heap_allocations = 0;
    std::uint64_t vm_heap_bytes_allocated = 0;
    std::size_t vm_peak_live_bytes = 0;
    std::uint64_t gc_collections = 0;
    double gc_total_pause_ms = 0.0;
    double gc_max_pause_ms = 0.0;
    std::size_t borrowed_views_bound = 0;
};

struct HostCallResult {
    Status status = Status::success();
    std::optional<Value> return_value; // Populated for non-unit return types
    VmProfile profile{};
};

struct DebugFrameView {
    std::uint16_t function_index = 0;
    std::size_t ip = 0;
    std::size_t current_inst_offset = 0;
    std::size_t stack_base = 0;
    std::size_t locals_base = 0;
    std::size_t local_count = 0;
    bool is_noalloc = false;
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
// locals pool, managed Heap/GC, zero-copy borrowed host views, @noalloc enforcement,
// execution/allocation profiling, and debugger hook.
class VM {
public:
    VM();

    // Executes a compiled Module starting at module.entry_function.
    [[nodiscard]] Status run(const Module& module,
                             std::ostream& out,
                             std::ostream* trace = nullptr,
                             VmOptions options = {},
                             DebugHook debug_hook = nullptr);

    // Invokes a specific function in `module` directly from a C++/Python host
    // with scalar arguments and zero-copy borrowed host views.
    [[nodiscard]] HostCallResult call_function(
        const Module& module,
        std::uint16_t fn_index,
        const std::vector<Value>& args,
        std::vector<BorrowedViewDescriptor> borrowed_views,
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
    [[nodiscard]] VmProfile profile() const noexcept;

private:
    HostCallResult execute_internal(const Module& module,
                                    std::uint16_t root_fn_index,
                                    bool root_is_host_call,
                                    const std::vector<Value>& root_args,
                                    std::vector<BorrowedViewDescriptor> borrowed_views,
                                    std::ostream& out,
                                    std::ostream* trace,
                                    VmOptions options,
                                    DebugHook debug_hook);

    void trace_roots(Heap& heap);

    Heap heap_;
    std::vector<Value> stack_;
    std::vector<Value> locals_values_;
    std::vector<std::uint8_t> locals_init_;
    std::vector<DebugFrameView> frames_;
    std::vector<BorrowedViewDescriptor> borrowed_views_;
    std::uint64_t call_epoch_counter_ = 0;
    std::size_t peak_stack_depth_ = 0;
    std::size_t peak_frame_depth_ = 0;
    std::uint64_t instructions_executed_ = 0;
    std::size_t last_views_bound_ = 0;
};

} // namespace tavs

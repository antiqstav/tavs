#pragma once

#include "vm/value.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace tavs {

enum class HeapObjKind : std::uint8_t {
    String,
    Array,
};

struct HeapObject {
    HeapObjKind kind = HeapObjKind::String;
    bool marked = false;
    std::size_t approx_bytes = 0;
    HeapObject* next = nullptr;

    explicit HeapObject(HeapObjKind k, std::size_t bytes) noexcept
        : kind(k), approx_bytes(bytes) {}
    virtual ~HeapObject() = default;
};

struct ObjString final : HeapObject {
    std::string chars;

    explicit ObjString(std::string s)
        : HeapObject(HeapObjKind::String, sizeof(ObjString) + s.capacity()),
          chars(std::move(s)) {}
};

struct ObjArray final : HeapObject {
    std::vector<Value> elements;

    explicit ObjArray(std::vector<Value> elems)
        : HeapObject(HeapObjKind::Array,
                     sizeof(ObjArray) + elems.capacity() * sizeof(Value)),
          elements(std::move(elems)) {}
};

struct GcStats {
    std::uint64_t total_allocations = 0;
    std::uint64_t cumulative_bytes_allocated = 0;
    std::uint64_t total_collections = 0;
    std::size_t live_objects = 0;
    std::size_t live_bytes = 0;
    std::size_t peak_live_bytes = 0;
    double total_pause_ms = 0.0;
    double max_pause_ms = 0.0;
};

// Non-moving managed heap with stop-the-world iterative mark-and-sweep GC.
class Heap {
public:
    using RootTracer = std::function<void(Heap&)>;

    static constexpr std::size_t kInitialGcThreshold = 64u * 1024u; // 64 KiB
    static constexpr std::size_t kMinGcThreshold = 16u * 1024u;     // 16 KiB

    Heap() = default;
    ~Heap();

    Heap(const Heap&) = delete;
    Heap& operator=(const Heap&) = delete;

    // Allocates heap objects, triggering GC when threshold/stress mode requires it.
    [[nodiscard]] ObjString* alloc_string(std::string chars, const RootTracer& trace_roots);
    [[nodiscard]] ObjArray* alloc_array(std::vector<Value> elems, const RootTracer& trace_roots);

    // Accounts for array growth (e.g. push) so memory accounting stays accurate.
    void notify_array_growth(ObjArray* arr, std::size_t old_capacity);

    // Temporary root protection for C++ code holding newly allocated pointers across allocations.
    void push_temp_root(HeapObject* obj) { temp_roots_.push_back(obj); }
    void pop_temp_root() noexcept {
        if (!temp_roots_.empty()) {
            temp_roots_.pop_back();
        }
    }

    // Explicit stop-the-world mark-and-sweep collection.
    void collect(const RootTracer& trace_roots);

    // Called by root tracers during GC mark phase.
    void mark_object(HeapObject* obj);
    void mark_value(const Value& val);

    // Releases all managed objects and resets stats/threshold.
    void clear() noexcept;

    void set_stress_mode(bool enabled) noexcept { stress_mode_ = enabled; }
    void set_next_gc_threshold(std::size_t bytes) noexcept { next_gc_threshold_ = bytes; }
    [[nodiscard]] const GcStats& stats() const noexcept { return stats_; }

private:
    void maybe_collect(const RootTracer& trace_roots);
    void register_object(HeapObject* obj);
    void drain_gray_stack();
    void sweep();

    HeapObject* head_ = nullptr;
    std::vector<HeapObject*> gray_stack_;
    std::vector<HeapObject*> temp_roots_;
    GcStats stats_{};
    std::size_t next_gc_threshold_ = kInitialGcThreshold;
    bool stress_mode_ = false;
};

struct TempRootGuard {
    Heap& heap;
    TempRootGuard(Heap& h, HeapObject* obj) : heap(h) { heap.push_temp_root(obj); }
    ~TempRootGuard() { heap.pop_temp_root(); }
    TempRootGuard(const TempRootGuard&) = delete;
    TempRootGuard& operator=(const TempRootGuard&) = delete;
};

} // namespace tavs

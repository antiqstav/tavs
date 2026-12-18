#include "vm/heap.hpp"

#include <algorithm>
#include <chrono>

namespace tavs {

Heap::~Heap() {
    clear();
}

void Heap::clear() noexcept {
    HeapObject* cur = head_;
    while (cur != nullptr) {
        HeapObject* next = cur->next;
        delete cur;
        cur = next;
    }
    head_ = nullptr;
    gray_stack_.clear();
    temp_roots_.clear();
    stats_ = GcStats{};
    next_gc_threshold_ = kInitialGcThreshold;
}

void Heap::maybe_collect(const RootTracer& trace_roots) {
    if (stress_mode_ || stats_.live_bytes >= next_gc_threshold_) {
        collect(trace_roots);
    }
}

void Heap::register_object(HeapObject* obj) {
    obj->next = head_;
    head_ = obj;
    ++stats_.total_allocations;
    stats_.cumulative_bytes_allocated += obj->approx_bytes;
    ++stats_.live_objects;
    stats_.live_bytes += obj->approx_bytes;
    stats_.peak_live_bytes = std::max(stats_.peak_live_bytes, stats_.live_bytes);
}

ObjString* Heap::alloc_string(std::string chars, const RootTracer& trace_roots) {
    maybe_collect(trace_roots);
    auto* obj = new ObjString(std::move(chars));
    register_object(obj);
    return obj;
}

ObjArray* Heap::alloc_array(std::vector<Value> elems, const RootTracer& trace_roots) {
    maybe_collect(trace_roots);
    auto* obj = new ObjArray(std::move(elems));
    register_object(obj);
    return obj;
}

void Heap::notify_array_growth(ObjArray* arr, std::size_t old_capacity) {
    const std::size_t new_capacity = arr->elements.capacity();
    if (new_capacity > old_capacity) {
        const std::size_t delta = (new_capacity - old_capacity) * sizeof(Value);
        arr->approx_bytes += delta;
        stats_.cumulative_bytes_allocated += delta;
        stats_.live_bytes += delta;
        stats_.peak_live_bytes = std::max(stats_.peak_live_bytes, stats_.live_bytes);
    }
}

void Heap::mark_object(HeapObject* obj) {
    if (obj == nullptr || obj->marked) {
        return;
    }
    obj->marked = true;
    gray_stack_.push_back(obj);
}

void Heap::mark_value(const Value& val) {
    if (val.is_object()) {
        mark_object(val.as_object());
    }
}

void Heap::drain_gray_stack() {
    while (!gray_stack_.empty()) {
        HeapObject* obj = gray_stack_.back();
        gray_stack_.pop_back();

        if (obj->kind == HeapObjKind::Array) {
            auto* arr = static_cast<ObjArray*>(obj);
            for (const Value& elem : arr->elements) {
                mark_value(elem);
            }
        }
    }
}

void Heap::sweep() {
    HeapObject** link = &head_;
    while (*link != nullptr) {
        HeapObject* cur = *link;
        if (cur->marked) {
            cur->marked = false;
            link = &cur->next;
        } else {
            *link = cur->next;
            stats_.live_bytes = (stats_.live_bytes >= cur->approx_bytes)
                                    ? (stats_.live_bytes - cur->approx_bytes)
                                    : 0;
            if (stats_.live_objects > 0) {
                --stats_.live_objects;
            }
            delete cur;
        }
    }
}

void Heap::collect(const RootTracer& trace_roots) {
    const auto t0 = std::chrono::steady_clock::now();

    // Mark explicit temporary roots first, then VM roots.
    for (HeapObject* obj : temp_roots_) {
        mark_object(obj);
    }
    if (trace_roots) {
        trace_roots(*this);
    }
    drain_gray_stack();
    sweep();

    const auto t1 = std::chrono::steady_clock::now();
    const double pause_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    ++stats_.total_collections;
    stats_.total_pause_ms += pause_ms;
    stats_.max_pause_ms = std::max(stats_.max_pause_ms, pause_ms);

    // Adaptive threshold: 2x live bytes with floor so tiny heaps don't thrash.
    next_gc_threshold_ = std::max(kMinGcThreshold, stats_.live_bytes * 2u);
}

} // namespace tavs

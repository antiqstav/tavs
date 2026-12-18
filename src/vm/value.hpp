#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>

namespace tavs {

struct HeapObject;
struct ObjString;
struct ObjArray;

enum class ValueKind : std::uint8_t {
    Int,
    Bool,
    Dec,
    F64,
    String,
    Array,
    ViewInt,
    ViewDec,
    ViewF64,
};

struct DecValue {
    std::int64_t raw = 0;
};

// Borrowed, immutable, host-owned contiguous buffer handle (zero-copy).
// Call-epoch validated at runtime so expired views can never be dereferenced.
struct ViewHandle {
    ValueKind kind = ValueKind::ViewInt;
    std::uint32_t descriptor_index = 0;
    std::uint64_t call_epoch = 0;
};

// Runtime VM value (no pointer tagging or NaN boxing).
// Heap pointers are managed by the VM's Heap; ViewHandles reference host buffers
// owned outside the GC heap and are never freed by the collector.
class Value {
public:
    constexpr Value() noexcept : storage_(std::int64_t{0}) {}

    static constexpr Value from_int(std::int64_t v) noexcept { return Value(v); }
    static constexpr Value from_bool(bool v) noexcept { return Value(v); }
    static constexpr Value from_dec(std::int64_t raw) noexcept { return Value(DecValue{raw}); }
    static constexpr Value from_f64(double v) noexcept { return Value(v); }
    static constexpr Value from_object(HeapObject* obj) noexcept { return Value(obj); }
    static constexpr Value from_view(ViewHandle vh) noexcept { return Value(vh); }

    [[nodiscard]] ValueKind kind() const noexcept;

    [[nodiscard]] constexpr bool is_int() const noexcept {
        return std::holds_alternative<std::int64_t>(storage_);
    }
    [[nodiscard]] constexpr bool is_bool() const noexcept {
        return std::holds_alternative<bool>(storage_);
    }
    [[nodiscard]] constexpr bool is_dec() const noexcept {
        return std::holds_alternative<DecValue>(storage_);
    }
    [[nodiscard]] constexpr bool is_f64() const noexcept {
        return std::holds_alternative<double>(storage_);
    }
    [[nodiscard]] constexpr bool is_object() const noexcept {
        return std::holds_alternative<HeapObject*>(storage_);
    }
    [[nodiscard]] constexpr bool is_view() const noexcept {
        return std::holds_alternative<ViewHandle>(storage_);
    }
    [[nodiscard]] bool is_string() const noexcept;
    [[nodiscard]] bool is_array() const noexcept;

    [[nodiscard]] constexpr std::int64_t as_int() const {
        return std::get<std::int64_t>(storage_);
    }
    [[nodiscard]] constexpr bool as_bool() const {
        return std::get<bool>(storage_);
    }
    [[nodiscard]] constexpr std::int64_t as_dec_raw() const {
        return std::get<DecValue>(storage_).raw;
    }
    [[nodiscard]] constexpr double as_f64() const {
        return std::get<double>(storage_);
    }
    [[nodiscard]] constexpr HeapObject* as_object() const {
        return std::get<HeapObject*>(storage_);
    }
    [[nodiscard]] constexpr ViewHandle as_view() const {
        return std::get<ViewHandle>(storage_);
    }
    [[nodiscard]] ObjString* as_string() const;
    [[nodiscard]] ObjArray* as_array() const;

    // Value equality for int, bool, dec, f64, string; identity for arrays/views.
    friend bool operator==(const Value& lhs, const Value& rhs) noexcept;

private:
    explicit constexpr Value(std::int64_t v) noexcept : storage_(v) {}
    explicit constexpr Value(bool v) noexcept : storage_(v) {}
    explicit constexpr Value(DecValue d) noexcept : storage_(d) {}
    explicit constexpr Value(double f) noexcept : storage_(f) {}
    explicit constexpr Value(HeapObject* obj) noexcept : storage_(obj) {}
    explicit constexpr Value(ViewHandle vh) noexcept : storage_(vh) {}

    std::variant<std::int64_t, bool, DecValue, double, HeapObject*, ViewHandle> storage_;
};

[[nodiscard]] bool operator==(const Value& lhs, const Value& rhs) noexcept;
[[nodiscard]] std::string format_value(const Value& value);

} // namespace tavs

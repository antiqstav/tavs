#pragma once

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
    String,
    Array,
};

// Runtime VM value (no pointer tagging or NaN boxing).
// Heap pointers are non-owning views managed by the VM's Heap and traced by GC.
class Value {
public:
    constexpr Value() noexcept : storage_(std::int64_t{0}) {}

    static constexpr Value from_int(std::int64_t v) noexcept { return Value(v); }
    static constexpr Value from_bool(bool v) noexcept { return Value(v); }
    static constexpr Value from_object(HeapObject* obj) noexcept { return Value(obj); }

    [[nodiscard]] ValueKind kind() const noexcept;

    [[nodiscard]] constexpr bool is_int() const noexcept {
        return std::holds_alternative<std::int64_t>(storage_);
    }
    [[nodiscard]] constexpr bool is_bool() const noexcept {
        return std::holds_alternative<bool>(storage_);
    }
    [[nodiscard]] constexpr bool is_object() const noexcept {
        return std::holds_alternative<HeapObject*>(storage_);
    }
    [[nodiscard]] bool is_string() const noexcept;
    [[nodiscard]] bool is_array() const noexcept;

    [[nodiscard]] constexpr std::int64_t as_int() const {
        return std::get<std::int64_t>(storage_);
    }
    [[nodiscard]] constexpr bool as_bool() const {
        return std::get<bool>(storage_);
    }
    [[nodiscard]] constexpr HeapObject* as_object() const {
        return std::get<HeapObject*>(storage_);
    }
    [[nodiscard]] ObjString* as_string() const;
    [[nodiscard]] ObjArray* as_array() const;

    // Value equality for int, bool, and string; reference equality for arrays.
    [[nodiscard]] friend bool operator==(const Value& lhs, const Value& rhs) noexcept;

private:
    explicit constexpr Value(std::int64_t v) noexcept : storage_(v) {}
    explicit constexpr Value(bool v) noexcept : storage_(v) {}
    explicit constexpr Value(HeapObject* obj) noexcept : storage_(obj) {}

    std::variant<std::int64_t, bool, HeapObject*> storage_;
};

[[nodiscard]] std::string format_value(const Value& value);

} // namespace tavs

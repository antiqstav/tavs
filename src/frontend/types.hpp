#pragma once

#include <cstdint>
#include <string>

namespace tavs {

enum class BaseType : std::uint8_t {
    Int    = 0,
    Bool   = 1,
    Unit   = 2,
    String = 3,
};

// Static type representation supporting scalars (int, bool, string, unit)
// and arbitrary homogeneous arrays (int[], bool[], string[], int[][], ...).
struct Type {
    BaseType base = BaseType::Unit;
    std::uint8_t array_depth = 0;

    static constexpr std::uint8_t kMaxArrayDepth = 16;

    static constexpr Type Int() noexcept { return Type{BaseType::Int, 0}; }
    static constexpr Type Bool() noexcept { return Type{BaseType::Bool, 0}; }
    static constexpr Type String() noexcept { return Type{BaseType::String, 0}; }
    static constexpr Type Unit() noexcept { return Type{BaseType::Unit, 0}; }

    static constexpr Type ArrayOf(Type elem) noexcept {
        return Type{elem.base, static_cast<std::uint8_t>(elem.array_depth + 1)};
    }

    [[nodiscard]] constexpr bool is_int() const noexcept {
        return array_depth == 0 && base == BaseType::Int;
    }
    [[nodiscard]] constexpr bool is_bool() const noexcept {
        return array_depth == 0 && base == BaseType::Bool;
    }
    [[nodiscard]] constexpr bool is_string() const noexcept {
        return array_depth == 0 && base == BaseType::String;
    }
    [[nodiscard]] constexpr bool is_unit() const noexcept {
        return array_depth == 0 && base == BaseType::Unit;
    }
    [[nodiscard]] constexpr bool is_array() const noexcept {
        return array_depth > 0;
    }
    [[nodiscard]] constexpr bool is_value_type() const noexcept {
        return !is_unit();
    }
    [[nodiscard]] constexpr Type element_type() const noexcept {
        return array_depth > 0
                   ? Type{base, static_cast<std::uint8_t>(array_depth - 1)}
                   : Type::Unit();
    }

    [[nodiscard]] constexpr bool operator==(const Type&) const noexcept = default;
};

[[nodiscard]] inline std::string type_name(Type type) {
    std::string out;
    switch (type.base) {
        case BaseType::Int:    out = "int"; break;
        case BaseType::Bool:   out = "bool"; break;
        case BaseType::String: out = "string"; break;
        case BaseType::Unit:   out = "unit"; break;
    }
    for (std::uint8_t i = 0; i < type.array_depth; ++i) {
        out += "[]";
    }
    return out;
}

} // namespace tavs

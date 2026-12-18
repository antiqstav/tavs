#pragma once

#include <cstdint>
#include <string>

namespace tavs {

enum class BaseType : std::uint8_t {
    Int    = 0,
    Bool   = 1,
    Unit   = 2,
    String = 3,
    Dec    = 4, // Fixed-point decimal (scale 4, int64_t raw / 10,000, Half-to-Even)
    F64    = 5, // IEEE-754 64-bit binary floating-point
};

// Static type representation supporting scalars (int, bool, string, dec, f64, unit),
// owned homogeneous arrays (T[]), and borrowed zero-copy host buffer views (view<T>).
struct Type {
    BaseType base = BaseType::Unit;
    std::uint8_t array_depth = 0;
    bool is_borrowed_view = false; // When true: immutable contiguous view<base> (array_depth == 0)

    static constexpr std::uint8_t kMaxArrayDepth = 16;

    static constexpr Type Int() noexcept { return Type{BaseType::Int, 0, false}; }
    static constexpr Type Bool() noexcept { return Type{BaseType::Bool, 0, false}; }
    static constexpr Type String() noexcept { return Type{BaseType::String, 0, false}; }
    static constexpr Type Unit() noexcept { return Type{BaseType::Unit, 0, false}; }
    static constexpr Type Dec() noexcept { return Type{BaseType::Dec, 0, false}; }
    static constexpr Type F64() noexcept { return Type{BaseType::F64, 0, false}; }

    static constexpr Type ArrayOf(Type elem) noexcept {
        return Type{elem.base, static_cast<std::uint8_t>(elem.array_depth + 1), false};
    }

    static constexpr Type ViewOf(BaseType elem_base) noexcept {
        return Type{elem_base, 0, true};
    }

    [[nodiscard]] constexpr bool is_int() const noexcept {
        return !is_borrowed_view && array_depth == 0 && base == BaseType::Int;
    }
    [[nodiscard]] constexpr bool is_bool() const noexcept {
        return !is_borrowed_view && array_depth == 0 && base == BaseType::Bool;
    }
    [[nodiscard]] constexpr bool is_string() const noexcept {
        return !is_borrowed_view && array_depth == 0 && base == BaseType::String;
    }
    [[nodiscard]] constexpr bool is_unit() const noexcept {
        return !is_borrowed_view && array_depth == 0 && base == BaseType::Unit;
    }
    [[nodiscard]] constexpr bool is_dec() const noexcept {
        return !is_borrowed_view && array_depth == 0 && base == BaseType::Dec;
    }
    [[nodiscard]] constexpr bool is_f64() const noexcept {
        return !is_borrowed_view && array_depth == 0 && base == BaseType::F64;
    }
    [[nodiscard]] constexpr bool is_array() const noexcept {
        return !is_borrowed_view && array_depth > 0;
    }
    [[nodiscard]] constexpr bool is_view() const noexcept {
        return is_borrowed_view;
    }
    [[nodiscard]] constexpr bool is_value_type() const noexcept {
        return !is_unit();
    }
    [[nodiscard]] constexpr Type element_type() const noexcept {
        if (is_borrowed_view) {
            return Type{base, 0, false};
        }
        return array_depth > 0
                   ? Type{base, static_cast<std::uint8_t>(array_depth - 1), false}
                   : Type::Unit();
    }

    [[nodiscard]] constexpr bool operator==(const Type&) const noexcept = default;
};

[[nodiscard]] inline bool is_valid_view_element(BaseType b) noexcept {
    return b == BaseType::Int || b == BaseType::Dec || b == BaseType::F64;
}

[[nodiscard]] inline std::string base_type_name(BaseType base) {
    switch (base) {
        case BaseType::Int:    return "int";
        case BaseType::Bool:   return "bool";
        case BaseType::String: return "string";
        case BaseType::Unit:   return "unit";
        case BaseType::Dec:    return "dec";
        case BaseType::F64:    return "f64";
    }
    return "<unknown>";
}

[[nodiscard]] inline std::string type_name(Type type) {
    if (type.is_borrowed_view) {
        return "view<" + base_type_name(type.base) + ">";
    }
    std::string out = base_type_name(type.base);
    for (std::uint8_t i = 0; i < type.array_depth; ++i) {
        out += "[]";
    }
    return out;
}

} // namespace tavs

#pragma once

#include "frontend/types.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <variant>

namespace tavs {

// Immutable compile-time / serialized constant pool entry (no GC pointers).
class Constant {
public:
    Constant() noexcept : storage_(std::int64_t{0}) {}

    static Constant from_int(std::int64_t v) noexcept { return Constant(v); }
    static Constant from_bool(bool v) noexcept { return Constant(v); }
    static Constant from_string(std::string s) noexcept { return Constant(std::move(s)); }

    [[nodiscard]] bool is_int() const noexcept {
        return std::holds_alternative<std::int64_t>(storage_);
    }
    [[nodiscard]] bool is_bool() const noexcept {
        return std::holds_alternative<bool>(storage_);
    }
    [[nodiscard]] bool is_string() const noexcept {
        return std::holds_alternative<std::string>(storage_);
    }

    [[nodiscard]] std::int64_t as_int() const { return std::get<std::int64_t>(storage_); }
    [[nodiscard]] bool as_bool() const { return std::get<bool>(storage_); }
    [[nodiscard]] const std::string& as_string() const { return std::get<std::string>(storage_); }

    [[nodiscard]] Type type() const noexcept {
        if (is_int()) return Type::Int();
        if (is_bool()) return Type::Bool();
        return Type::String();
    }

    [[nodiscard]] friend bool operator==(const Constant& a, const Constant& b) noexcept {
        return a.storage_ == b.storage_;
    }

private:
    explicit Constant(std::int64_t v) noexcept : storage_(v) {}
    explicit Constant(bool v) noexcept : storage_(v) {}
    explicit Constant(std::string s) noexcept : storage_(std::move(s)) {}

    std::variant<std::int64_t, bool, std::string> storage_;
};

[[nodiscard]] std::string format_constant(const Constant& constant);

} // namespace tavs

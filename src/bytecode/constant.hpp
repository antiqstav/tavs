#pragma once

#include "frontend/types.hpp"

#include <bit>
#include <cstdint>
#include <string>
#include <utility>
#include <variant>

namespace tavs {

struct DecConstant {
    std::int64_t raw = 0;
    [[nodiscard]] constexpr bool operator==(const DecConstant&) const noexcept = default;
};

// Immutable compile-time / serialized constant pool entry (no GC pointers).
class Constant {
public:
    Constant() noexcept : storage_(std::int64_t{0}) {}

    static Constant from_int(std::int64_t v) noexcept { return Constant(v); }
    static Constant from_bool(bool v) noexcept { return Constant(v); }
    static Constant from_string(std::string s) noexcept { return Constant(std::move(s)); }
    static Constant from_dec(std::int64_t raw) noexcept { return Constant(DecConstant{raw}); }
    static Constant from_f64(double v) noexcept { return Constant(v); }

    [[nodiscard]] bool is_int() const noexcept {
        return std::holds_alternative<std::int64_t>(storage_);
    }
    [[nodiscard]] bool is_bool() const noexcept {
        return std::holds_alternative<bool>(storage_);
    }
    [[nodiscard]] bool is_string() const noexcept {
        return std::holds_alternative<std::string>(storage_);
    }
    [[nodiscard]] bool is_dec() const noexcept {
        return std::holds_alternative<DecConstant>(storage_);
    }
    [[nodiscard]] bool is_f64() const noexcept {
        return std::holds_alternative<double>(storage_);
    }

    [[nodiscard]] std::int64_t as_int() const { return std::get<std::int64_t>(storage_); }
    [[nodiscard]] bool as_bool() const { return std::get<bool>(storage_); }
    [[nodiscard]] const std::string& as_string() const { return std::get<std::string>(storage_); }
    [[nodiscard]] std::int64_t as_dec_raw() const { return std::get<DecConstant>(storage_).raw; }
    [[nodiscard]] double as_f64() const { return std::get<double>(storage_); }

    [[nodiscard]] Type type() const noexcept {
        if (is_int()) return Type::Int();
        if (is_bool()) return Type::Bool();
        if (is_dec()) return Type::Dec();
        if (is_f64()) return Type::F64();
        return Type::String();
    }

    // Bit-exact comparison for f64 constants so -0.0 and +0.0 stay distinct in constant pools.
    [[nodiscard]] friend bool operator==(const Constant& a, const Constant& b) noexcept {
        if (a.storage_.index() != b.storage_.index()) return false;
        if (a.is_f64()) {
            return std::bit_cast<std::uint64_t>(a.as_f64()) ==
                   std::bit_cast<std::uint64_t>(b.as_f64());
        }
        return a.storage_ == b.storage_;
    }

private:
    explicit Constant(std::int64_t v) noexcept : storage_(v) {}
    explicit Constant(bool v) noexcept : storage_(v) {}
    explicit Constant(std::string s) noexcept : storage_(std::move(s)) {}
    explicit Constant(DecConstant d) noexcept : storage_(d) {}
    explicit Constant(double f) noexcept : storage_(f) {}

    std::variant<std::int64_t, bool, std::string, DecConstant, double> storage_;
};

[[nodiscard]] std::string format_constant(const Constant& constant);

} // namespace tavs

#pragma once

#include <cstdint>
#include <limits>

namespace tavs {

enum class MathError {
    None,
    Overflow,
    DivisionByZero,
};

struct MathResult {
    std::int64_t value = 0;
    MathError error = MathError::None;

    [[nodiscard]] constexpr bool ok() const noexcept {
        return error == MathError::None;
    }

    static constexpr MathResult success(std::int64_t v) noexcept {
        return MathResult{v, MathError::None};
    }

    static constexpr MathResult fail(MathError err) noexcept {
        return MathResult{0, err};
    }
};

// Every check below runs BEFORE performing host signed arithmetic so C++
// signed integer overflow undefined behavior can never occur.

[[nodiscard]] constexpr MathResult checked_add(std::int64_t left, std::int64_t right) noexcept {
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();
    constexpr auto kMax = std::numeric_limits<std::int64_t>::max();

    if (right > 0 && left > kMax - right) {
        return MathResult::fail(MathError::Overflow);
    }
    if (right < 0 && left < kMin - right) {
        return MathResult::fail(MathError::Overflow);
    }
    return MathResult::success(left + right);
}

[[nodiscard]] constexpr MathResult checked_sub(std::int64_t left, std::int64_t right) noexcept {
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();
    constexpr auto kMax = std::numeric_limits<std::int64_t>::max();

    if (right < 0 && left > kMax + right) {
        return MathResult::fail(MathError::Overflow);
    }
    if (right > 0 && left < kMin + right) {
        return MathResult::fail(MathError::Overflow);
    }
    return MathResult::success(left - right);
}

[[nodiscard]] constexpr MathResult checked_neg(std::int64_t operand) noexcept {
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();
    if (operand == kMin) {
        return MathResult::fail(MathError::Overflow);
    }
    return MathResult::success(-operand);
}

[[nodiscard]] constexpr MathResult checked_mul(std::int64_t left, std::int64_t right) noexcept {
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();
    constexpr auto kMax = std::numeric_limits<std::int64_t>::max();

    if (left == 0 || right == 0) {
        return MathResult::success(0);
    }
    if ((left == kMin && right == -1) || (right == kMin && left == -1)) {
        return MathResult::fail(MathError::Overflow);
    }

    if (left > 0) {
        if (right > 0) {
            if (left > kMax / right) {
                return MathResult::fail(MathError::Overflow);
            }
        } else {
            if (right < kMin / left) {
                return MathResult::fail(MathError::Overflow);
            }
        }
    } else {
        if (right > 0) {
            if (left < kMin / right) {
                return MathResult::fail(MathError::Overflow);
            }
        } else {
            if (left < kMax / right) {
                return MathResult::fail(MathError::Overflow);
            }
        }
    }

    return MathResult::success(left * right);
}

[[nodiscard]] constexpr MathResult checked_div(std::int64_t left, std::int64_t right) noexcept {
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();

    if (right == 0) {
        return MathResult::fail(MathError::DivisionByZero);
    }
    if (left == kMin && right == -1) {
        return MathResult::fail(MathError::Overflow);
    }
    return MathResult::success(left / right);
}

[[nodiscard]] constexpr MathResult checked_mod(std::int64_t left, std::int64_t right) noexcept {
    constexpr auto kMin = std::numeric_limits<std::int64_t>::min();

    if (right == 0) {
        return MathResult::fail(MathError::DivisionByZero);
    }
    if (left == kMin && right == -1) {
        return MathResult::fail(MathError::Overflow);
    }
    return MathResult::success(left % right);
}

} // namespace tavs

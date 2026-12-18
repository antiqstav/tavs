#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace tavs {

// Parses decimal digits into a signed 64-bit integer without overflowing host int64_t.
// When `negated` is true, permits magnitude up to 9223372036854775808 (INT64_MIN).
[[nodiscard]] inline std::optional<std::int64_t> parse_int64_literal(
    std::string_view digits,
    bool negated) noexcept {
    if (digits.empty()) {
        return std::nullopt;
    }

    constexpr std::uint64_t kMaxPos =
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    constexpr std::uint64_t kMaxNeg = kMaxPos + 1ULL;
    const std::uint64_t limit = negated ? kMaxNeg : kMaxPos;

    std::uint64_t mag = 0;
    for (char ch : digits) {
        if (ch < '0' || ch > '9') {
            return std::nullopt;
        }
        const auto digit = static_cast<std::uint64_t>(ch - '0');
        if (mag > (limit - digit) / 10ULL) {
            return std::nullopt;
        }
        mag = mag * 10ULL + digit;
    }

    if (!negated) {
        return static_cast<std::int64_t>(mag);
    }
    if (mag == kMaxNeg) {
        return std::numeric_limits<std::int64_t>::min();
    }
    return -static_cast<std::int64_t>(mag);
}

} // namespace tavs

#pragma once

#include "vm/checked_math.hpp"

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace tavs {

// Tavs fixed-point decimal contract (v3.0):
//   - Stored as signed 64-bit scaled integer: logical value = raw / 10,000.
//   - Scale = 4 decimal places (0.0001 precision: sub-cent / basis-point exactness).
//   - Rounding mode for multiplication, division, dec_round, and f64_to_dec:
//     IEEE Round Half-to-Even (Banker's Rounding).
//   - Portable 128-bit intermediate arithmetic (no __int128 compiler extension required).

inline constexpr std::int64_t kDecScale = 10000;
inline constexpr std::uint32_t kDecScaleDigits = 4;

enum class RoundingMode : std::uint8_t {
    HalfEven = 1,
};

struct U128 {
    std::uint64_t hi = 0;
    std::uint64_t lo = 0;
};

[[nodiscard]] constexpr U128 mul_u64_to_u128(std::uint64_t a, std::uint64_t b) noexcept {
    const std::uint64_t a_lo = a & 0xFFFFFFFFULL;
    const std::uint64_t a_hi = a >> 32u;
    const std::uint64_t b_lo = b & 0xFFFFFFFFULL;
    const std::uint64_t b_hi = b >> 32u;

    const std::uint64_t p0 = a_lo * b_lo;
    const std::uint64_t p1 = a_lo * b_hi;
    const std::uint64_t p2 = a_hi * b_lo;
    const std::uint64_t p3 = a_hi * b_hi;

    const std::uint64_t mid = (p0 >> 32u) + (p1 & 0xFFFFFFFFULL) + (p2 & 0xFFFFFFFFULL);
    const std::uint64_t lo = (p0 & 0xFFFFFFFFULL) | (mid << 32u);
    const std::uint64_t hi = p3 + (p1 >> 32u) + (p2 >> 32u) + (mid >> 32u);
    return U128{hi, lo};
}

struct U128DivMod {
    U128 quot{};
    std::uint64_t rem = 0;
};

[[nodiscard]] constexpr U128DivMod divmod_u128_by_u64(U128 num, std::uint64_t den) noexcept {
    // Fast path when dividend fits in 64 bits (covers virtually all practical prices/notionals).
    if (num.hi == 0) {
        return U128DivMod{U128{0, num.lo / den}, num.lo % den};
    }

    // Fast path for 32-bit divisors (such as kDecScale = 10000): 3 hardware divisions.
    if (den <= 0xFFFFFFFFULL) {
        const std::uint64_t q_hi = num.hi / den;
        const std::uint64_t r_hi = num.hi % den;

        const std::uint64_t part1 = (r_hi << 32u) | (num.lo >> 32u);
        const std::uint64_t q1 = part1 / den;
        const std::uint64_t r1 = part1 % den;

        const std::uint64_t part2 = (r1 << 32u) | (num.lo & 0xFFFFFFFFULL);
        const std::uint64_t q0 = part2 / den;
        const std::uint64_t rem = part2 % den;

        return U128DivMod{U128{q_hi, (q1 << 32u) | q0}, rem};
    }

    // General exact 128-bit restoring binary long division for any 64-bit divisor.
    U128 q{0, 0};
    std::uint64_t rem = 0;
    bool rem_overflow = false;
    for (int bit = 127; bit >= 0; --bit) {
        const std::uint64_t in_bit = (bit >= 64)
                                         ? ((num.hi >> (bit - 64)) & 1ULL)
                                         : ((num.lo >> bit) & 1ULL);
        rem_overflow = (rem >> 63u) != 0;
        rem = (rem << 1u) | in_bit;
        if (rem_overflow || rem >= den) {
            rem -= den;
            if (bit >= 64) {
                q.hi |= (1ULL << (bit - 64));
            } else {
                q.lo |= (1ULL << bit);
            }
        }
    }
    return U128DivMod{q, rem};
}

[[nodiscard]] constexpr std::uint64_t abs_i64_to_u64(std::int64_t v) noexcept {
    if (v >= 0) {
        return static_cast<std::uint64_t>(v);
    }
    return ~static_cast<std::uint64_t>(v) + 1ULL;
}

[[nodiscard]] constexpr MathResult finish_signed_rounded_u128(U128DivMod dm,
                                                              std::uint64_t den,
                                                              bool negative) noexcept {
    // IEEE Round Half-to-Even (Banker's Rounding) without overflowing 2*rem.
    const std::uint64_t half = den >> 1u;
    const bool den_is_odd = (den & 1ULL) != 0;
    const bool round_up =
        (dm.rem > half) || (!den_is_odd && dm.rem == half && (dm.quot.lo & 1ULL) != 0);

    if (round_up) {
        ++dm.quot.lo;
        if (dm.quot.lo == 0) {
            ++dm.quot.hi;
        }
    }

    constexpr std::uint64_t kMaxPos =
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    constexpr std::uint64_t kMaxNeg = kMaxPos + 1ULL;

    if (dm.quot.hi != 0) {
        return MathResult::fail(MathError::Overflow);
    }
    if (!negative) {
        if (dm.quot.lo > kMaxPos) {
            return MathResult::fail(MathError::Overflow);
        }
        return MathResult::success(static_cast<std::int64_t>(dm.quot.lo));
    }
    if (dm.quot.lo > kMaxNeg) {
        return MathResult::fail(MathError::Overflow);
    }
    if (dm.quot.lo == kMaxNeg) {
        return MathResult::success(std::numeric_limits<std::int64_t>::min());
    }
    return MathResult::success(-static_cast<std::int64_t>(dm.quot.lo));
}

[[nodiscard]] constexpr MathResult dec_add(std::int64_t a, std::int64_t b) noexcept {
    return checked_add(a, b);
}

[[nodiscard]] constexpr MathResult dec_sub(std::int64_t a, std::int64_t b) noexcept {
    return checked_sub(a, b);
}

[[nodiscard]] constexpr MathResult dec_neg(std::int64_t a) noexcept {
    return checked_neg(a);
}

[[nodiscard]] constexpr MathResult dec_abs(std::int64_t a) noexcept {
    if (a == std::numeric_limits<std::int64_t>::min()) {
        return MathResult::fail(MathError::Overflow);
    }
    return MathResult::success(a < 0 ? -a : a);
}

[[nodiscard]] constexpr MathResult dec_mul(std::int64_t a, std::int64_t b) noexcept {
    if (a == 0 || b == 0) {
        return MathResult::success(0);
    }
    const bool negative = (a < 0) != (b < 0);
    const U128 prod = mul_u64_to_u128(abs_i64_to_u64(a), abs_i64_to_u64(b));
    const U128DivMod dm = divmod_u128_by_u64(prod, static_cast<std::uint64_t>(kDecScale));
    return finish_signed_rounded_u128(dm, static_cast<std::uint64_t>(kDecScale), negative);
}

[[nodiscard]] constexpr MathResult dec_div(std::int64_t a, std::int64_t b) noexcept {
    if (b == 0) {
        return MathResult::fail(MathError::DivisionByZero);
    }
    if (a == 0) {
        return MathResult::success(0);
    }
    const bool negative = (a < 0) != (b < 0);
    const U128 num = mul_u64_to_u128(abs_i64_to_u64(a), static_cast<std::uint64_t>(kDecScale));
    const std::uint64_t den = abs_i64_to_u64(b);
    const U128DivMod dm = divmod_u128_by_u64(num, den);
    return finish_signed_rounded_u128(dm, den, negative);
}

[[nodiscard]] constexpr MathResult dec_from_int(std::int64_t n) noexcept {
    return checked_mul(n, kDecScale);
}

// Rounds a scale-4 decimal to `places` decimal digits (0 <= places <= 4) using Half-to-Even.
[[nodiscard]] constexpr MathResult dec_round(std::int64_t raw, std::int64_t places) noexcept {
    if (places < 0 || places > static_cast<std::int64_t>(kDecScaleDigits)) {
        return MathResult::fail(MathError::Overflow);
    }
    if (places == static_cast<std::int64_t>(kDecScaleDigits) || raw == 0) {
        return MathResult::success(raw);
    }
    std::uint64_t factor = 1;
    for (std::int64_t i = places; i < static_cast<std::int64_t>(kDecScaleDigits); ++i) {
        factor *= 10ULL;
    }
    const bool negative = raw < 0;
    const std::uint64_t mag = abs_i64_to_u64(raw);
    U128DivMod dm{U128{0, mag / factor}, mag % factor};
    const MathResult rounded_units = finish_signed_rounded_u128(dm, factor, negative);
    if (!rounded_units.ok()) {
        return rounded_units;
    }
    return checked_mul(rounded_units.value, static_cast<std::int64_t>(factor));
}

[[nodiscard]] inline double dec_to_f64(std::int64_t raw) noexcept {
    return static_cast<double>(raw) / static_cast<double>(kDecScale);
}

// Converts an IEEE-754 double to scale-4 fixed-point dec using Half-to-Even.
// Rejects NaN, Inf, and values outside signed 64-bit scaled range.
[[nodiscard]] inline MathResult f64_to_dec(double x) noexcept {
    if (!std::isfinite(x)) {
        return MathResult::fail(MathError::Overflow);
    }
    const double scaled = x * static_cast<double>(kDecScale);
    if (!std::isfinite(scaled)) {
        return MathResult::fail(MathError::Overflow);
    }
    // Round half-to-even explicitly without relying on host fesetround state.
    const double fl = std::floor(scaled);
    const double frac = scaled - fl;
    double rounded = fl;
    if (frac > 0.5) {
        rounded = fl + 1.0;
    } else if (frac == 0.5) {
        const double half_fl = std::floor(fl * 0.5);
        if (fl != half_fl * 2.0) {
            rounded = fl + 1.0;
        }
    }
    // INT64_MAX as double rounds up to 2^63 (9223372036854775808.0), so use strict upper bound.
    constexpr double kMinD = -9223372036854775808.0;
    constexpr double kMaxExclusiveD = 9223372036854775808.0;
    if (rounded < kMinD || rounded >= kMaxExclusiveD) {
        return MathResult::fail(MathError::Overflow);
    }
    return MathResult::success(static_cast<std::int64_t>(rounded));
}

[[nodiscard]] inline MathResult f64_to_int(double x) noexcept {
    if (!std::isfinite(x)) {
        return MathResult::fail(MathError::Overflow);
    }
    const double t = std::trunc(x);
    constexpr double kMinD = -9223372036854775808.0;
    constexpr double kMaxExclusiveD = 9223372036854775808.0;
    if (t < kMinD || t >= kMaxExclusiveD) {
        return MathResult::fail(MathError::Overflow);
    }
    return MathResult::success(static_cast<std::int64_t>(t));
}

// Parses decimal text (without trailing 'd' suffix), e.g. "12.34", "0.0005", "100".
// Rejects more than 4 fractional digits or signed 64-bit scaled overflow.
[[nodiscard]] inline std::optional<std::int64_t> parse_dec_literal(
    std::string_view text,
    bool negated) noexcept {
    if (text.empty()) {
        return std::nullopt;
    }

    const std::size_t dot = text.find('.');
    const std::string_view int_part = (dot == std::string_view::npos) ? text : text.substr(0, dot);
    const std::string_view frac_part =
        (dot == std::string_view::npos) ? std::string_view{} : text.substr(dot + 1);

    if (int_part.empty() || frac_part.size() > kDecScaleDigits) {
        return std::nullopt;
    }

    constexpr std::uint64_t kMaxPos =
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    constexpr std::uint64_t kMaxNeg = kMaxPos + 1ULL;
    const std::uint64_t limit = negated ? kMaxNeg : kMaxPos;

    std::uint64_t mag = 0;
    for (char ch : int_part) {
        if (ch < '0' || ch > '9') return std::nullopt;
        const auto d = static_cast<std::uint64_t>(ch - '0');
        if (mag > (limit - d) / 10ULL) return std::nullopt;
        mag = mag * 10ULL + d;
    }

    // Scale integer part by 10,000 and add padded fractional digits.
    for (std::size_t i = 0; i < kDecScaleDigits; ++i) {
        std::uint64_t d = 0;
        if (i < frac_part.size()) {
            const char ch = frac_part[i];
            if (ch < '0' || ch > '9') return std::nullopt;
            d = static_cast<std::uint64_t>(ch - '0');
        }
        if (mag > (limit - d) / 10ULL) return std::nullopt;
        mag = mag * 10ULL + d;
    }

    if (!negated) {
        return static_cast<std::int64_t>(mag);
    }
    if (mag == kMaxNeg) {
        return std::numeric_limits<std::int64_t>::min();
    }
    return -static_cast<std::int64_t>(mag);
}

[[nodiscard]] inline std::string format_dec(std::int64_t raw) {
    const bool neg = raw < 0;
    const std::uint64_t mag = abs_i64_to_u64(raw);
    const std::uint64_t whole = mag / static_cast<std::uint64_t>(kDecScale);
    const std::uint64_t frac = mag % static_cast<std::uint64_t>(kDecScale);

    std::string out;
    if (neg) {
        out.push_back('-');
    }
    out += std::to_string(whole);
    out.push_back('.');
    std::string frac_str = std::to_string(frac);
    if (frac_str.size() < kDecScaleDigits) {
        out.append(kDecScaleDigits - frac_str.size(), '0');
    }
    out += frac_str;
    return out;
}

} // namespace tavs

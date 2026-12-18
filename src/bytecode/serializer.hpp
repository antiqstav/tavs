#pragma once

#include "bytecode/module.hpp"
#include "common/diagnostic.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace tavs {

namespace tbc {
inline constexpr std::uint8_t kMagic[4] = {'T', 'B', 'C', '\0'};
inline constexpr std::uint16_t kVersionMajor = 3;
inline constexpr std::uint16_t kVersionMinor = 0;

inline constexpr std::uint32_t kFlagHasDebugInfo = 0x00000001u;
inline constexpr std::uint32_t kKnownFlagsMask = kFlagHasDebugInfo;

inline constexpr std::uint8_t kFnFlagExported = 0x01u;
inline constexpr std::uint8_t kFnFlagNoAlloc  = 0x02u;
inline constexpr std::uint8_t kKnownFnFlagsMask = kFnFlagExported | kFnFlagNoAlloc;

inline constexpr std::size_t kMaxFileBytes = 32u * 1024u * 1024u;           // 32 MiB
inline constexpr std::size_t kMaxCodeBytes = 16u * 1024u * 1024u;           // 16 MiB per function
inline constexpr std::size_t kMaxStringConstantBytes = 4u * 1024u * 1024u;  // 4 MiB per string literal
inline constexpr std::size_t kMaxFunctionNameBytes = 1024u;
inline constexpr std::size_t kMaxSourceNameBytes = 4096u;
inline constexpr std::size_t kMaxCompilerVersionBytes = 64u;
inline constexpr std::size_t kMaxDependencies = 1024u;
inline constexpr std::size_t kMaxDependencyPathBytes = 4096u;
} // namespace tbc

struct SerializeOptions {
    bool include_debug = true;
};

struct SerializeResult {
    std::optional<std::vector<std::uint8_t>> bytes;
    std::optional<Diagnostic> error;

    [[nodiscard]] bool ok() const noexcept { return bytes.has_value() && !error.has_value(); }
};

struct DeserializeResult {
    std::optional<Module> module;
    std::optional<Diagnostic> error;

    [[nodiscard]] bool ok() const noexcept { return module.has_value() && !error.has_value(); }
};

[[nodiscard]] SerializeResult serialize_module(const Module& module,
                                               SerializeOptions options = {});
[[nodiscard]] DeserializeResult deserialize_module(const std::vector<std::uint8_t>& bytes);

[[nodiscard]] Status write_binary_file(const std::string& path,
                                       const std::vector<std::uint8_t>& bytes);
[[nodiscard]] std::optional<std::vector<std::uint8_t>> read_binary_file(
    const std::string& path,
    std::string& error_out);

} // namespace tavs

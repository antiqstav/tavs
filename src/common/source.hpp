#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace tavs {

// Byte range [offset, offset + length) inside a SourceFile.
struct SourceSpan {
    std::size_t offset = 0;
    std::size_t length = 0;

    [[nodiscard]] constexpr bool operator==(const SourceSpan&) const noexcept = default;
};

// 1-based line and 1-based byte column within that line (ASCII convention).
struct SourceLocation {
    std::size_t line = 1;
    std::size_t column = 1;

    [[nodiscard]] constexpr bool operator==(const SourceLocation&) const noexcept = default;
};

// Owns source text so spans and diagnostics never reference dangling buffers.
class SourceFile {
public:
    SourceFile(std::string name, std::string text);

    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    [[nodiscard]] const std::string& text() const noexcept { return text_; }

    // Maps any byte offset (clamped to text_.size()) to 1-based line and column.
    [[nodiscard]] SourceLocation location_of(std::size_t byte_offset) const noexcept;

    // Returns the text of a 1-based line without trailing CR/LF characters.
    [[nodiscard]] std::string_view line_text(std::size_t line_1based) const noexcept;

private:
    std::string name_;
    std::string text_;
    std::vector<std::size_t> line_starts_;
};

} // namespace tavs

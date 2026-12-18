#include "common/source.hpp"

#include <algorithm>
#include <utility>

namespace tavs {

SourceFile::SourceFile(std::string name, std::string text)
    : name_(std::move(name)), text_(std::move(text)) {
    line_starts_.push_back(0);
    for (std::size_t i = 0; i < text_.size(); ++i) {
        if (text_[i] == '\n') {
            line_starts_.push_back(i + 1);
        }
    }
}

SourceLocation SourceFile::location_of(std::size_t byte_offset) const noexcept {
    const std::size_t clamped = std::min(byte_offset, text_.size());
    // Find the first line start strictly greater than `clamped`.
    const auto it = std::upper_bound(line_starts_.begin(), line_starts_.end(), clamped);
    const std::size_t line_index =
        (it == line_starts_.begin()) ? 0 : static_cast<std::size_t>((it - line_starts_.begin()) - 1);
    const std::size_t line_start = line_starts_[line_index];
    return SourceLocation{
        line_index + 1,
        (clamped - line_start) + 1,
    };
}

std::string_view SourceFile::line_text(std::size_t line_1based) const noexcept {
    if (line_1based == 0 || line_1based > line_starts_.size()) {
        return {};
    }
    const std::size_t start = line_starts_[line_1based - 1];
    std::size_t end = (line_1based < line_starts_.size())
                          ? line_starts_[line_1based]
                          : text_.size();

    while (end > start && (text_[end - 1] == '\n' || text_[end - 1] == '\r')) {
        --end;
    }
    return std::string_view(text_).substr(start, end - start);
}

} // namespace tavs

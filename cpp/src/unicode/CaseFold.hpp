#pragma once

#include <string>
#include <string_view>

namespace unicode {

// Unicode's default case folding, in full, so that "ß" folds to "ss" (The
// Unicode Standard, §3.13). What it gives may not be normalized.
class CaseFold {
public:
    // Throws std::invalid_argument for text that is not UTF-8.
    [[nodiscard]] static std::string fold(std::string_view text);

    CaseFold() = delete;
    ~CaseFold() = delete;
    CaseFold(const CaseFold&) = delete;
    CaseFold& operator=(const CaseFold&) = delete;
    CaseFold(CaseFold&&) = delete;
    CaseFold& operator=(CaseFold&&) = delete;
};

} // namespace unicode

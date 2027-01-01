// POM2 Apple II Emulator — GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <string_view>

namespace pom2::libretro::playlist {

inline constexpr std::size_t maxDisks = 256;

inline std::string_view trim(std::string_view text)
{
    constexpr std::string_view whitespace = " \t\r\n\v\f";
    const auto first = text.find_first_not_of(whitespace);
    if (first == std::string_view::npos) return {};
    return text.substr(first, text.find_last_not_of(whitespace) - first + 1);
}

// The frontend copy and the local loader must agree on line boundaries.
class Lines {
    std::string_view rest_;
public:
    explicit Lines(std::string_view text) : rest_(text) {
        if (rest_.substr(0, 3) == "\xef\xbb\xbf") rest_.remove_prefix(3);
    }
    bool next(std::string_view& line) {
        if (rest_.empty()) return false;
        line = rest_.substr(0, rest_.find_first_of("\r\n"));
        rest_.remove_prefix(line.size());
        if (!rest_.empty()) rest_.remove_prefix(rest_.substr(0, 2) == "\r\n" ? 2 : 1);
        line = trim(line);
        return true;
    }
};

} // namespace pom2::libretro::playlist

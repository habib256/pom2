// Pom1 Apple 1 Emulator
// Copyright (C) 2000-2026 Verhille Arnaud

#include "sfxbeep/SfxAsmExport.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <sstream>
#include <string_view>

namespace sfxbeep {

std::string sanitizeName(const std::string& raw) {
    std::string out;
    for (char c : raw) {
        unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u))      out += static_cast<char>(std::tolower(u));
        else if (c == '_' || c == '-' || c == ' ') out += '_';
        // anything else is dropped
    }
    // strip leading underscores/digits so the label is a valid ca65 identifier
    std::size_t b = 0;
    while (b < out.size() && (out[b] == '_' || std::isdigit(static_cast<unsigned char>(out[b]))))
        ++b;
    out.erase(0, b);
    if (out.empty()) out = "sfx";
    return out;
}

static std::string hex2(uint8_t v) {
    static const char* d = "0123456789ABCDEF";
    std::string s = "$";
    s += d[(v >> 4) & 0xF];
    s += d[v & 0xF];
    return s;
}

std::string formatSfxAsm(const SfxModel& model) {
    const std::string label = "sfx_" + sanitizeName(model.name());
    std::ostringstream os;
    os << "; " << label
       << " -- 1-bit beeper SFX (period,length steps; length 0 ends).\n"
       << "; Generated for dev/lib/beep/beep_sfx.asm -- `.include` then "
          "LDX #<" << label << " / LDY #>" << label << " / JSR sfx_play.\n";
    os << label << ":\n";
    for (std::size_t i = 0; i < model.size(); ++i) {
        const Step& s = model.at(i);
        os << "        .byte " << hex2(s.period) << ", " << hex2(s.length)
           << "          ; step " << i << "\n";
    }
    os << "        .byte $00, $00          ; end\n";
    return os.str();
}

// --- parsing ----------------------------------------------------------------

static std::string_view trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

static bool parseByte(std::string_view token, uint8_t& byte) {
    token = trim(token);
    if (token.empty()) return false;
    const bool hex = token.front() == '$';
    if (hex || token.front() == '+') token.remove_prefix(1);
    if (token.empty()) return false;
    const char* end = token.data() + token.size();
    const auto result = std::from_chars(token.data(), end, byte, hex ? 16 : 10);
    return result.ec == std::errc{} && result.ptr == end;
}

std::vector<ParsedSfx> parseSfxAsm(const std::string& text) {
    std::vector<ParsedSfx> out;
    std::istringstream in(text);
    std::string raw;
    ParsedSfx cue;
    int period = -1;
    bool firstLine = true;
    while (std::getline(in, raw)) {
        std::string_view line(raw);
        if (firstLine && line.substr(0, 3) == "\xEF\xBB\xBF") line.remove_prefix(3);
        firstLine = false;
        line = trim(line.substr(0, line.find(';')));
        const auto colon = line.find(':');
        if (colon != std::string_view::npos) {
            cue = {};
            period = -1;
            const auto label = trim(line.substr(0, colon));
            if (label.substr(0, 4) != "sfx_" || label.size() == 4 ||
                label.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_", 4)
                    != std::string_view::npos) continue;
            cue.name = label.substr(4);
            line = trim(line.substr(colon + 1));
        }
        if (cue.name.empty() || line.empty()) continue;
        const auto split = line.find_first_of(" \t");
        const auto directive = line.substr(0, split);
        if (split == std::string_view::npos || directive.size() != 5 ||
            !std::equal(directive.begin(), directive.end(), ".byte",
                        [](unsigned char a, char b) { return std::tolower(a) == b; })) {
            cue = {};
            continue;
        }

        // ca65 emits a contiguous byte stream regardless of directive boundaries.
        auto operands = line.substr(split);
        for (;;) {
            const auto comma = operands.find(',');
            uint8_t byte = 0;
            if (!parseByte(operands.substr(0, comma), byte)) {
                cue = {};
                break;
            }
            if (period < 0) period = byte;
            else if (byte == 0) {
                out.push_back(std::move(cue));
                cue = {};
                break;
            } else {
                cue.steps.push_back({static_cast<uint8_t>(period), byte});
                period = -1;
            }
            if (comma == std::string_view::npos) break;
            operands.remove_prefix(comma + 1);
        }
    }
    return out;
}

}  // namespace sfxbeep

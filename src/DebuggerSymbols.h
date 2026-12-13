// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
// User symbols, independent of the CPU and UI. Imports are transactional.
#ifndef POM2_DEBUGGER_SYMBOLS_H
#define POM2_DEBUGGER_SYMBOLS_H

#include "DebugAddress.h"

#include <charconv>
#include <cstdint>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace pom2 {

inline std::string_view debuggerTextWithoutBom(std::string_view text)
{
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    return text;
}

class DebuggerSymbols {
    static bool hexPrefix(std::string_view text) {
        return text.substr(0, 2) == "0x" || text.substr(0, 2) == "0X";
    }
public:
    static bool address(std::string_view text, uint16_t& out) {
        if (!text.empty() && text.front() == '$') text.remove_prefix(1);
        else if (hexPrefix(text)) text.remove_prefix(2);
        if (text.empty()) return false;
        unsigned value = 0;
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value, 16);
        if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value > 0xFFFF)
            return false;
        out = static_cast<uint16_t>(value);
        return true;
    }

    bool resolveName(std::string_view name, uint16_t& out) const {
        const auto it = names_.find(std::string(name));
        if (it != names_.end()) { out = it->second.addr; return true; }
        return false;
    }

    bool resolve(std::string_view name, uint16_t& out) const {
        return resolveName(name, out) || address(name, out);
    }

    bool resolveLocation(std::string_view text, DebugAddress& out) const {
        DebugAddress value;
        const auto colon = text.find(':');
        const bool qualified = colon != std::string_view::npos &&
                               DebugBank::parse(text.substr(0, colon), value.bank);
        const auto target = qualified ? text.substr(colon + 1) : text;
        // A numeric prefix explicitly selects an address, even when a label
        // happens to use that spelling. Bare tokens can still name labels.
        if ((target.substr(0, 1) == "$" || hexPrefix(target)) && address(target, value.addr)) {
            out = value;
            return true;
        }
        const auto named = names_.find(std::string(text));
        if (named != names_.end()) { out=named->second; return true; }
        if (colon != std::string_view::npos && !qualified) return false;
        if (!(qualified ? resolve(target, value.addr) : address(target, value.addr))) return false;
        out=value; return true;
    }

    /// The label of the cell an access names, else an unqualified one at its
    /// address. Compared as cells (physicalCell): under the A15 flip a label
    /// written `aux0:$8123` names the line fetched at `$0123`, and one written
    /// `aux0a15:$0123` names that cell when it is reached unflipped.
    // First enabled file wins. Keep aliases, but never display a name
    // whose lookup would jump to a different cell.
    const auto& names() const { return names_; }
    unsigned merge(const DebuggerSymbols& other) {
        unsigned conflicts = 0;
        for (const auto& [name, at] : other.names_) {
            auto result = names_.emplace(name, at);
            if (!(physicalCell(result.first->second) == physicalCell(at))) ++conflicts;
        }
        for (const auto& [at, name] : other.labels_) {
            const auto cell = physicalCell(at);
            if (!(physicalCell(names_.at(name)) == cell)) continue;
            if (cells_.emplace(cell, name).second) labels_.emplace(at, name);
            else if (cells_.at(cell) != name) ++conflicts;
        }
        return conflicts;
    }

    bool visible = true;
    std::string label(uint16_t addr, DebugBank bank = {}) const {
        if (!visible) return {};
        auto it = cells_.find(physicalCell({addr,bank}));
        if (it == cells_.end()) it = cells_.find({addr,{}});
        return it == cells_.end() ? std::string{} : it->second;
    }

    std::size_t size() const { return names_.size(); }
    /// Every label by address as its file spells it, for an exporter that
    /// names whole routines (ProfileExport.h: the nearest label at or below a
    /// PC).
    const std::map<DebugAddress, std::string>& labels() const { return labels_; }

    /// AppleWin: "0800 NAME"; VICE/cc65: "al 000800 .NAME";
    /// assembler assignments: "NAME = $0800" or "NAME EQU $0800".
    /// Optional POM2 bank qualifiers (aux1:$0800); numeric addresses stay 16-bit.
    bool load(std::string_view text, std::string& error) {
        error.clear();
        if (text.size() > 4 * 1024 * 1024) { error = "Symbol file exceeds 4 MiB"; return false; }
        std::map<std::string, DebugAddress> names;
        std::map<DebugAddress, std::string> labels, cells;
        std::istringstream input{std::string(debuggerTextWithoutBom(text))};
        std::string line;
        std::size_t number = 0;
        std::size_t skipped = 0;
        while (std::getline(input, line)) {
            ++number;
            const auto comment = line.find_first_of(";#");
            if (comment != std::string::npos) line.resize(comment);
            const auto equals = line.find('=');
            if (equals != std::string::npos && line.find('=', equals + 1) == std::string::npos) line.replace(equals, 1, " = ");
            std::istringstream words(line);
            std::string first, second, third, extra, name, value;
            if (!(words >> first)) continue;
            words >> second >> third >> extra;
            const bool assignment = second == "=" || (second.size() == 3 &&
                (second[0] == 'e' || second[0] == 'E') && (second[1] == 'q' || second[1] == 'Q') &&
                (second[2] == 'u' || second[2] == 'U'));
            if (first == "al" && !assignment && !third.empty() && extra.empty()) {
                // VICE's own form (and [B] ACME 0.96.4 symbol.c, --vicelabels):
                // `al C:09ae .name`, C: being the computer's memory, no bank.
                value = second.size() > 2 && (second[0] == 'C' || second[0] == 'c') && second[1] == ':'
                            ? second.substr(2) : second;
                name = third;
            } else if (assignment && !third.empty() && extra.empty()) {
                name = first;
                value = third;
            } else if (!second.empty() && third.empty()) {
                value = first;
                name = second;
            }
            // An assembler's symbol list also holds CONSTANTS that are no
            // address: ACME's `-l` file writes a negative one as $fffffffe,
            // one above 16 bits as $12345, a float as 3.5. One such line
            // used to refuse the whole file, and with it every label of the
            // program. They are skipped and counted; an AppleWin or VICE
            // line that does not parse is still an error, as is a conflict.
            const bool validName = !name.empty() && name.size() <= 255 &&
                name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.$@:") == std::string::npos;
            DebugAddress addr;
            const bool validAddress = validName && DebuggerSymbols{}.resolveLocation(value, addr);
            if (assignment && validName && !validAddress && value.find(':') == std::string::npos) {
                ++skipped;
                continue;
            }
            const auto prior = names.find(name);
            if (!validAddress || (prior != names.end() ? prior->second != addr : names.size() >= 65536)) {
                error = "Invalid or conflicting symbol at line " + std::to_string(number);
                return false;
            }
            if (prior != names.end()) continue;
            names.emplace(name, addr);
            labels.emplace(addr, name);
            cells.emplace(physicalCell(addr), name);   // the first one wins, as above
        }
        names_ = std::move(names);
        labels_ = std::move(labels);
        cells_ = std::move(cells);
        skippedConstants_ = skipped;
        return true;
    }
    /// Assignments of the last load whose value was no 16-bit address.
    std::size_t skippedConstants() const { return skippedConstants_; }

private:
    std::size_t skippedConstants_ = 0;
    std::map<std::string, DebugAddress> names_;
    std::map<DebugAddress, std::string> labels_;
    std::map<DebugAddress, std::string> cells_;   // labels_ keyed by physicalCell
};

} // namespace pom2
#endif

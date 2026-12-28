// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
// User symbols, independent of the CPU and UI. Imports are transactional.
#ifndef POM2_DEBUGGER_SYMBOLS_H
#define POM2_DEBUGGER_SYMBOLS_H

#include "DebugAddress.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>
#include <cstdint>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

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
        // A cell another file already names keeps that name; this file's
        // names for it stay visible as aliases (and count as conflicts).
        const auto alias = [&](const DebugAddress& cell, const std::string& name) {
            auto& list = aliases_[cell];
            if (cells_.at(cell) != name && std::find(list.begin(), list.end(), name) == list.end())
                list.push_back(name);
        };
        for (const auto& [at, name] : other.labels_) {
            const auto cell = physicalCell(at);
            if (!(physicalCell(names_.at(name)) == cell)) continue;
            if (cells_.emplace(cell, name).second) labels_.emplace(at, name);
            else if (cells_.at(cell) != name) { ++conflicts; alias(cell, name); }
        }
        for (const auto& [cell, list] : other.aliases_)
            for (const auto& name : list)
                if (cells_.count(cell) && physicalCell(names_.at(name)) == cell) alias(cell, name);
        return conflicts;
    }

    bool visible = true;
    std::string label(uint16_t addr, DebugBank bank = {}) const {
        return visible ? labelAt(addr, bank) : std::string{};
    }
    /// The same, also while the labels are hidden.
    std::string labelAt(uint16_t addr, DebugBank bank = {}) const {
        auto it = cells_.find(physicalCell({addr,bank}));
        if (it == cells_.end()) it = cells_.find({addr,{}});
        return it == cells_.end() ? std::string{} : it->second;
    }

    std::size_t size() const { return names_.size(); }
    /// Every label by address as its file spells it, for an exporter that
    /// names whole routines (ProfileExport.h: the nearest label at or below a
    /// PC).
    const std::map<DebugAddress, std::string>& labels() const { return labels_; }

    /// The value of an assembler EQUATE (`NAME = value`, `NAME EQU value`):
    /// the assembler's own number syntax — `$hex` (and `0x` hex), `%binary`,
    /// plain DECIMAL — where the label-list formats below write bare hex.
    /// Observed with ACME 0.97 (2026-12-16): `x = 128` is listed `$80`,
    /// `y = %1010` `$a`, `w = 0x20` `$20`. The same prefixes in other
    /// assemblers (Merlin, ca65) are assumed, not checked. A POM2 bank
    /// qualifier keeps POM2's own spelling, hex after the
    /// colon (`aux1:0800`, docs/debugger-banks.md). Anything else — an
    /// expression (`ptr + 1`), a float, a negative — is not read here.
    /// `tooWide`: a well-formed number above 16 bits (a constant, no address).
    ///
    /// One exception keeps POM2's older contract, under which every bare
    /// equate was hexadecimal (until 2026-12-16): a bare run of three or more
    /// DIGITS that starts with a ZERO (`BUF EQU 0300`) is still read as hex,
    /// and `legacyHex` says so. Assemblers do not pad a decimal with zeroes
    /// (the rule's premise, owner's decision of 2026-12-16), so such a number
    /// was written for the old reading; read as decimal it would land
    /// silently elsewhere ($012C). `0`, `00`, `128` and `2048`
    /// stay decimal. A bare `0C00` (a hex letter) is not read at all.
    static bool equateValue(std::string_view text, DebugAddress& out, bool& tooWide,
                            bool& legacyHex) {
        tooWide = false;
        legacyHex = false;
        const auto colon = text.find(':');
        if (colon != std::string_view::npos)
            return DebuggerSymbols{}.resolveLocation(text, out);
        int base = 10;
        if (!text.empty() && text.front() == '$') { base = 16; text.remove_prefix(1); }
        else if (hexPrefix(text)) { base = 16; text.remove_prefix(2); }
        else if (!text.empty() && text.front() == '%') { base = 2; text.remove_prefix(1); }
        else if (text.size() >= 3 && text.front() == '0' &&
                 text.find_first_not_of("0123456789") == std::string_view::npos) {
            base = 16;
            legacyHex = true;
        }
        if (text.empty() || text.size() > 32) return false;
        unsigned long long value = 0;
        const auto r = std::from_chars(text.data(), text.data() + text.size(), value, base);
        if (r.ptr != text.data() + text.size()) return false;
        if (r.ec == std::errc::result_out_of_range || value > 0xFFFF) { tooWide = true; return false; }
        if (r.ec != std::errc{}) return false;
        out = {static_cast<uint16_t>(value), {}};
        return true;
    }

    /// AppleWin: "0800 NAME"; VICE/cc65: "al 000800 .NAME" — bare numbers
    /// there ARE hex; assembler equates: "NAME = $0800", "NAME EQU 2048"
    /// (equateValue: the assembler's number syntax). ACME's `-l` list
    /// (observed: ACME 0.97 "Zem", 28 June 2020, run on 2026-12-16) writes
    /// `<TAB>name<TAB>= $hex`, a `+2` / `+3` after the name when the symbol
    /// forces 16- or 24-bit addressing (`wide+2 = $20` is `wide`), `!addr` in
    /// front of an address under `-Wtype-mismatch`, and `; unused` after one
    /// the program never referenced; its order is its symbol tree's, not the
    /// file's. Optional POM2 bank qualifiers (aux1:$0800).
    ///
    /// A line that cannot be read — an expression, a Merlin `]LOOP`
    /// variable, a malformed entry — is skipped and counted
    /// (unreadableLines()), as a constant wider than 16 bits is
    /// (skippedConstants()); a file in which NOTHING could be read is still
    /// refused, as is an assignment giving a name a second address. A
    /// zero-padded bare equate (`BUF EQU 0300`) is read as hex and counted
    /// (legacyHexEquates()). A label list row giving a name a second address
    /// (ld65 -Ln flattens scoped labels) is skipped and counted
    /// (repeatedNames()), the first address kept. Several names at one cell:
    /// the label shown is the most plausible — an address by declaration
    /// (`!addr`, a label-list line, a bank-qualified equate) before a plain
    /// equate, and a plain one the assembler marked `; unused` last; the
    /// first in the file among equals — and the others stay listed
    /// (aliases()).
    bool load(std::string_view text, std::string& error) {
        error.clear();
        if (text.size() > 4 * 1024 * 1024) { error = "Symbol file exceeds 4 MiB"; return false; }
        struct Entry { std::string name; DebugAddress at; int rank; std::size_t order; };
        std::map<std::string, DebugAddress> names;
        std::vector<Entry> entries;
        std::istringstream input{std::string(debuggerTextWithoutBom(text))};
        std::string line;
        std::size_t number = 0;
        std::size_t skipped = 0, unreadable = 0, firstUnreadable = 0, repeated = 0, firstRepeated = 0;
        std::size_t legacyHex = 0, firstLegacyHex = 0;
        const auto ci = [](const std::string& a, const char* b) {
            if (a.size() != std::strlen(b)) return false;
            for (std::size_t i = 0; i < a.size(); ++i)
                if (std::tolower(static_cast<unsigned char>(a[i])) != b[i]) return false;
            return true;
        };
        while (std::getline(input, line)) {
            ++number;
            const auto comment = line.find_first_of(";#");
            const bool unused = comment != std::string::npos &&
                                line.find("unused", comment) != std::string::npos;
            if (comment != std::string::npos) line.resize(comment);
            const auto equals = line.find('=');
            if (equals != std::string::npos && line.find('=', equals + 1) == std::string::npos) line.replace(equals, 1, " = ");
            std::istringstream words(line);
            std::string first, second, third, extra, name, value;
            if (!(words >> first)) continue;
            // ACME's `!addr` in front: an address by declaration.
            const bool addrHint = ci(first, "!addr");
            if (addrHint && !(words >> first)) first.clear();
            words >> second >> third >> extra;
            const bool assignment = second == "=" || ci(second, "equ");
            bool listForm = false;
            if (first == "al" && !assignment && !third.empty() && extra.empty()) {
                // VICE's own form (and [B] ACME 0.96.4 symbol.c, --vicelabels):
                // `al C:09ae .name`, C: being the computer's memory, no bank.
                value = second.size() > 2 && (second[0] == 'C' || second[0] == 'c') && second[1] == ':'
                            ? second.substr(2) : second;
                name = third;
                listForm = true;
            } else if (assignment && !third.empty() && extra.empty()) {
                name = first;
                value = third;
                // ACME's forced-width suffix belongs to the dump, not the name.
                if (name.size() > 2 && name[name.size() - 2] == '+' &&
                    (name.back() == '2' || name.back() == '3'))
                    name.resize(name.size() - 2);
            } else if (!second.empty() && third.empty() && !addrHint) {
                value = first;
                name = second;
                listForm = true;
            }
            const bool validName = !name.empty() && name.size() <= 255 &&
                name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.$@:") == std::string::npos;
            DebugAddress addr;
            bool tooWide = false, padded = false;
            const bool validAddress = validName &&
                (listForm ? DebuggerSymbols{}.resolveLocation(value, addr)
                          : equateValue(value, addr, tooWide, padded));
            if (!validAddress) {
                // An assembler's symbol list also holds CONSTANTS that are no
                // address: ACME's `-l` file writes a negative one as
                // $fffffffe, one above 16 bits as $12345, a float as 3.5.
                // Counted apart from the lines that could not be read at all.
                const bool constant = validName && !listForm &&
                    (tooWide || ((value.find('.') != std::string::npos || value.front() == '-') &&
                                 value.find(':') == std::string::npos));
                if (constant) ++skipped;
                else if (!unreadable++) firstUnreadable = number;
                continue;
            }
            const auto prior = names.find(name);
            // A label LIST repeats a name at another address as a matter of
            // course: ld65 -Ln (V2.18, run 2026-12-16) writes a scoped label
            // by its own name, so two .procs with a `loop:` each list `.loop`
            // twice. The first address is kept, the others are counted
            // (repeatedNames). In an assignment it stays a refusal: an
            // assembler would have refused it too.
            if (listForm && prior != names.end() && prior->second != addr) {
                if (!repeated++) firstRepeated = number;
                continue;
            }
            if (prior != names.end() ? prior->second != addr : names.size() >= 65536) {
                error = "Invalid or conflicting symbol at line " + std::to_string(number);
                return false;
            }
            if (prior != names.end()) continue;
            if (padded && !legacyHex++) firstLegacyHex = number;
            names.emplace(name, addr);
            const bool qualified = addr.bank.kind != DebugBank::Any;
            const int rank = addrHint || listForm || qualified ? 2 : unused ? 0 : 1;
            entries.push_back({name, addr, rank, entries.size()});
        }
        if (names.empty() && unreadable) {
            error = "No symbol could be read (line " + std::to_string(firstUnreadable) + " first)";
            return false;
        }
        // The most plausible name of each cell first; the rest are aliases.
        std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
            return a.rank > b.rank;
        });
        std::map<DebugAddress, std::string> labels, cells;
        std::map<DebugAddress, std::vector<std::string>> aliases;
        for (const Entry& e : entries) {
            labels.emplace(e.at, e.name);
            const auto cell = physicalCell(e.at);
            if (!cells.emplace(cell, e.name).second) aliases[cell].push_back(e.name);
        }
        names_ = std::move(names);
        labels_ = std::move(labels);
        cells_ = std::move(cells);
        aliases_ = std::move(aliases);
        skippedConstants_ = skipped;
        unreadableLines_ = unreadable;
        repeatedNames_ = repeated;
        firstRepeatedLine_ = firstRepeated;
        firstUnreadableLine_ = firstUnreadable;
        legacyHexEquates_ = legacyHex;
        firstLegacyHexLine_ = firstLegacyHex;
        return true;
    }
    /// Equates of the last load read as HEX by the zero-padded rule
    /// (equateValue: `BUF EQU 0300` is $0300), and the first one's line.
    std::size_t legacyHexEquates() const { return legacyHexEquates_; }
    std::size_t firstLegacyHexLine() const { return firstLegacyHexLine_; }
    /// Assignments of the last load whose value was no 16-bit address.
    std::size_t skippedConstants() const { return skippedConstants_; }
    /// Lines of the last load that could not be read, and the first one.
    std::size_t unreadableLines() const { return unreadableLines_; }
    std::size_t firstUnreadableLine() const { return firstUnreadableLine_; }
    /// Label-list rows of the last load that named, again, a name already
    /// given another address (skipped: the first address is kept).
    std::size_t repeatedNames() const { return repeatedNames_; }
    std::size_t firstRepeatedLine() const { return firstRepeatedLine_; }
    /// "N symbols loaded" and what was left out — the Symbols tab's status.
    std::string loadSummary() const {
        std::string out = std::to_string(names_.size()) + " symbols loaded";
        if (skippedConstants_)
            out += ", " + std::to_string(skippedConstants_) + " constants skipped (no 16-bit address)";
        if (unreadableLines_)
            out += ", " + std::to_string(unreadableLines_) + " unreadable lines skipped (first: line " +
                   std::to_string(firstUnreadableLine_) + ")";
        if (legacyHexEquates_)
            out += ", " + std::to_string(legacyHexEquates_) +
                   " zero-padded equates read as hexadecimal (first: line " +
                   std::to_string(firstLegacyHexLine_) + ")";
        if (repeatedNames_)
            out += ", " + std::to_string(repeatedNames_) + " names repeated at another address skipped (first: line " +
                   std::to_string(firstRepeatedLine_) + ")";
        return out;
    }
    /// The OTHER names of the cell the label of (`addr`, `bank`) names, in
    /// the order they would be chosen ("" each when none): the listing's
    /// tooltip shows them.
    std::vector<std::string> aliases(uint16_t addr, DebugBank bank = {}) const {
        if (!visible) return {};
        auto it = cells_.find(physicalCell({addr,bank}));
        DebugAddress key = physicalCell({addr,bank});
        if (it == cells_.end()) { key = {addr,{}}; it = cells_.find(key); }
        if (it == cells_.end()) return {};
        const auto found = aliases_.find(key);
        return found == aliases_.end() ? std::vector<std::string>{} : found->second;
    }

private:
    std::size_t skippedConstants_ = 0;
    std::size_t unreadableLines_ = 0, firstUnreadableLine_ = 0;
    std::size_t repeatedNames_ = 0, firstRepeatedLine_ = 0;
    std::size_t legacyHexEquates_ = 0, firstLegacyHexLine_ = 0;
    std::map<DebugAddress, std::vector<std::string>> aliases_;   // keyed like cells_
    std::map<std::string, DebugAddress> names_;
    std::map<DebugAddress, std::string> labels_;
    std::map<DebugAddress, std::string> cells_;   // labels_ keyed by physicalCell
};

} // namespace pom2
#endif

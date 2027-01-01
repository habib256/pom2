// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
// cc65 debug information (ld65 --dbgfile / cl65 -g -Wl --dbgfile) turned into
// the two texts the debugger already reads: a `.p2map` source map
// (DebuggerSourceMap) and a symbol list (DebuggerSymbols). Nothing new is
// loaded by the panel — the conversion feeds the existing transactional
// importers, so their bounds and refusals still apply.
//
// [B] cc65 ld65 source @ eebf54af (2026-11): the file is one record per line,
// `kind<TAB>key=value,key=value…`. Strings are quoted and NOT escaped
// (dbgfile.c / segments.c print "%s" verbatim). The records used here:
//   seg   id, start=0x%06lX (absolute), size, addrsize   — segments.c:641
//   span  id, seg, start (offset in the segment), size    — span.c:229
//   line  id, file, line, [type], [count], [span=a+b…]   — lineinfo.c:267
//   file  id, name                                       — fileinfo.c:243
//   scope id, name, [parent]                              — scopes.c
//   sym   id, name, [scope|parent], val, [seg], type=lab|equ|imp — dbgsyms.c:368
// Line types (lidefs.h): 0 assembler source, 1 external (the C source cc65
// passes through), 2 macro expansion, 3 macro parameter.
//
// Choices the format does not make for us:
//  * An address covered by several line records takes the external (C) line
//    first, then the assembler line, then a macro body line; parameter
//    expansions are ignored. Equal kinds: the narrower span wins (a C
//    statement inside a C statement). DebuggerSourceMap refuses overlapping
//    ranges, so the map is built per byte and run-length encoded.
//  * cc65 bank numbers come from the linker config and name nothing POM2
//    knows, so ranges and symbols are written unqualified (the fallback for
//    every bank) unless the caller names a POM2 bank.
//  * Symbols: labels only. An `equ` is as often a constant (COUNT = 5) as an
//    address, and a constant would label zero page. Scoped labels are
//    written the ca65 way, `draw::loop`; a cheap local hangs off its owner,
//    `start@loop`. A name already taken by a different address is skipped
//    and counted, since one conflict refuses a whole DebuggerSymbols import.
#ifndef POM2_CC65_DEBUG_INFO_H
#define POM2_CC65_DEBUG_INFO_H

#include "DebuggerSourceMap.h"   // kMaxSourceMapBytes
#include "Utf8Path.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <iomanip>
#include <map>
#include <climits>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace pom2::cc65dbg {

struct Conversion {
    std::string text;          ///< .p2map or symbol-list text
    std::size_t entries = 0;   ///< ranges or symbols written
    std::size_t skipped = 0;   ///< records left out (out of range, name conflict)
};

namespace detail {

using Attrs = std::map<std::string, std::string, std::less<>>;

inline bool number(std::string_view text, unsigned long& out)
{
    int base = 10;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        text.remove_prefix(2); base = 16;
    }
    if (text.empty()) return false;
    const auto r = std::from_chars(text.data(), text.data() + text.size(), out, base);
    return r.ec == std::errc{} && r.ptr == text.data() + text.size();
}

inline bool attr(const Attrs& a, std::string_view key, unsigned long& out)
{
    const auto it = a.find(key);
    return it != a.end() && number(it->second, out);
}

inline std::string text(const Attrs& a, std::string_view key)
{
    const auto it = a.find(key);
    return it == a.end() ? std::string{} : it->second;
}

/// `kind<TAB>k=v,k="v",…` → kind + attributes. False on a malformed line.
inline bool record(std::string_view line, std::string& kind, Attrs& out)
{
    out.clear();
    const auto tab = line.find_first_of("\t ");
    if (tab == std::string_view::npos) { kind = std::string(line); return !kind.empty(); }
    kind = std::string(line.substr(0, tab));
    std::size_t i = tab;
    while (i < line.size() && (line[i] == '\t' || line[i] == ' ')) ++i;
    while (i < line.size()) {
        const auto eq = line.find('=', i);
        if (eq == std::string_view::npos) return false;
        std::string key(line.substr(i, eq - i));
        std::size_t v = eq + 1;
        std::string value;
        if (v < line.size() && line[v] == '"') {
            const auto close = line.find('"', v + 1);
            if (close == std::string_view::npos) return false;
            value = std::string(line.substr(v + 1, close - v - 1));
            i = close + 1;
        } else {
            const auto comma = line.find(',', v);
            const auto stop = comma == std::string_view::npos ? line.size() : comma;
            value = std::string(line.substr(v, stop - v));
            i = stop;
        }
        if (key.empty() || !out.emplace(std::move(key), std::move(value)).second) return false;
        if (i < line.size()) {
            if (line[i] != ',') return false;
            ++i;
        }
    }
    return true;
}

struct Seg   { unsigned long start = 0, size = 0x10000; };
struct Span  { unsigned long seg = 0, start = 0, size = 0; };
struct Line  { unsigned long file = 0, line = 0, type = 0; std::vector<unsigned long> spans; };
struct Scope { std::string name; long parent = -1; };
struct Sym   { std::string name; long scope = -1, parent = -1; unsigned long val = 0; bool label = false; };

struct Info {
    std::map<unsigned long, std::string> files;
    std::map<unsigned long, Seg> segs;
    std::map<unsigned long, Span> spans;
    std::vector<Line> lines;
    std::map<unsigned long, Scope> scopes;
    std::map<unsigned long, Sym> syms;
};

inline bool parse(std::string_view input, Info& info, std::string& error)
{
    input = debuggerTextWithoutBom(input);
    std::size_t pos = 0, number_ = 0;
    bool versioned = false;
    std::string kind; Attrs a;
    while (pos < input.size()) {
        auto end = input.find('\n', pos);
        if (end == std::string_view::npos) end = input.size();
        std::string_view line = input.substr(pos, end - pos);
        pos = end + 1; ++number_;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty()) continue;
        if (!record(line, kind, a)) {
            error = "Malformed cc65 debug record at line " + std::to_string(number_) + ".";
            return false;
        }
        unsigned long id = 0;
        if (kind == "version") {
            unsigned long major = 0;
            if (!attr(a, "major", major) || major != 2) {
                error = "Unsupported cc65 debug-info version (POM2 reads major=2).";
                return false;
            }
            versioned = true;
            continue;
        }
        if (!versioned) { error = "Not a cc65 debug file (no version record first)."; return false; }
        const bool hasId = attr(a, "id", id);
        // Keep -1 for an absent reference. Malformed or out-of-range IDs
        // must never turn a local symbol into a global one.
        const auto reference = [&](const char* key, long& result) {
            if (!a.count(key)) return true;
            unsigned long v = 0;
            if (!attr(a, key, v) || v > LONG_MAX) return false;
            result = static_cast<long>(v);
            return true;
        };
        // ld65 prints the name as it got it: the ANSI code page on Windows.
        if (kind == "file" && hasId) {
            auto path = utf8OrWindows1252(text(a, "name"));
            if (path.size() > 4096 || path.find('\0') != std::string::npos) path.clear();
            info.files[id] = std::move(path);
        } else if (kind == "seg" && hasId) {
            Seg s;
            if (attr(a, "start", s.start) && (!a.count("size") || attr(a, "size", s.size)))
                info.segs[id] = s;
        } else if (kind == "span" && hasId) {
            Span s;
            if (attr(a, "seg", s.seg) && attr(a, "start", s.start) && attr(a, "size", s.size))
                info.spans[id] = s;
        } else if (kind == "line") {
            Line l;
            if (!attr(a, "file", l.file) || !attr(a, "line", l.line)) continue;
            // Only an absent type defaults to assembler. Invalid types get no rank.
            if (a.count("type") && !attr(a, "type", l.type)) l.type = 3;
            const std::string spans = text(a, "span");
            std::size_t p = 0;
            while (p < spans.size()) {
                const auto plus = spans.find('+', p);
                const auto stop = plus == std::string::npos ? spans.size() : plus;
                unsigned long s = 0;
                if (!number(std::string_view(spans).substr(p, stop - p), s) || plus == spans.size() - 1) {
                    l.spans.clear();
                    break;
                }
                l.spans.push_back(s);
                p = stop + 1;
            }
            if (!l.spans.empty()) info.lines.push_back(std::move(l));
        } else if (kind == "scope" && hasId) {
            Scope s; s.name = text(a, "name");
            if (!reference("parent", s.parent)) continue;
            info.scopes[id] = std::move(s);
        } else if (kind == "sym" && hasId) {
            Sym s; s.name = text(a, "name");
            if (!reference("scope", s.scope) || !reference("parent", s.parent) || s.name.empty()) continue;
            s.label = text(a, "type") == "lab" && attr(a, "val", s.val);
            info.syms[id] = std::move(s);
        }
    }
    if (!versioned) { error = "Not a cc65 debug file (no version record)."; return false; }
    return true;
}

/// The longest name toSymbols writes (DebuggerSymbols' own limit).
constexpr std::size_t kMaxSymbolName = 255;

// Both walks below follow parent links up to 64 levels, and a crafted file
// can make a scope or a label its own parent with a name of megabytes. So
// the length is counted first, from the names in place, and nothing is built
// for a name that cannot be kept.

/// `outer::inner::` for scope `id` into `path`. False, with nothing built,
/// when it would be longer than a symbol name may be.
inline bool scopePath(const Info& info, long id, std::string& path)
{
    std::vector<const std::string*> parts;
    std::size_t length = 0;
    for (int depth = 0; id >= 0; ++depth) {
        if (depth == 64) return false; // Cyclic or too deep to qualify reliably.
        const auto it = info.scopes.find(static_cast<unsigned long>(id));
        if (it == info.scopes.end()) {
            if (id == 0 && info.scopes.empty()) break; // minimal dumps omit the root
            return false;
        }
        if (!it->second.name.empty()) {
            length += it->second.name.size() + 2;
            if (length > kMaxSymbolName) return false;
            parts.push_back(&it->second.name);
        }
        id = it->second.parent;
    }
    path.clear();
    for (auto p = parts.rbegin(); p != parts.rend(); ++p) { path += **p; path += "::"; }
    return true;
}

/// The label's full name — its scope path, then a cheap local's owners —
/// into `name`. False when it would be longer than a symbol name may be.
inline bool symbolName(const Info& info, const Sym& sym, std::string& name)
{
    std::vector<const Sym*> chain{&sym};     // innermost first
    std::size_t length = sym.name.size();
    if (length > kMaxSymbolName) return false;
    for (int depth = 0; chain.back()->parent >= 0; ++depth) {
        if (depth == 64) return false;
        const auto owner = info.syms.find(static_cast<unsigned long>(chain.back()->parent));
        if (owner == info.syms.end()) return false;
        length += owner->second.name.size();
        if (length > kMaxSymbolName) return false;
        chain.push_back(&owner->second);
    }
    std::string path;
    if (!scopePath(info, chain.back()->scope, path) || path.size() + length > kMaxSymbolName)
        return false;
    name = std::move(path);
    for (auto s = chain.rbegin(); s != chain.rend(); ++s) name += (*s)->name;
    return true;
}

inline std::string qualified(std::string_view bank, unsigned addr)
{
    std::ostringstream out;
    if (!bank.empty()) out << bank << ':';
    out << '$' << std::uppercase << std::hex << std::setw(4) << std::setfill('0') << addr;
    return out.str();
}

} // namespace detail

/// The .p2map text for the lines of `dbg`. `bank` is a POM2 bank qualifier
/// ("aux1", "main") or empty for the unqualified fallback.
inline bool toSourceMap(std::string_view dbg, Conversion& out, std::string& error,
                        std::string_view bank = {})
{
    out = {}; error.clear();
    detail::Info info;
    if (!detail::parse(dbg, info, error)) return false;
    // Rank: external (C) 3, assembler 2, macro body 1; parameter expansions skipped.
    struct Owner { uint8_t rank = 0; unsigned long size = 0; long line = -1; };
    std::vector<Owner> owner(0x10000);
    // Every byte a line's span covers is visited, so the work is lines x
    // spans x span size: a crafted file of a few MB naming one 64 KB span
    // again and again ("span=1+1+1...", or a million lines) would hold the UI
    // thread for minutes. A span counts once per line,
    // and the bytes visited stop at 256 passes over the whole 64 KB — a real
    // program covers each byte with a C line, its assembler line and perhaps
    // a macro's, a few passes at most. What the cap leaves out is skipped.
    constexpr unsigned long long kMaxCoveredBytes = 256ull * 0x10000;
    unsigned long long covered = 0;
    for (std::size_t i = 0; i < info.lines.size(); ++i) {
        const auto& l = info.lines[i];
        const uint8_t rank = l.type == 1 ? 3 : l.type == 0 ? 2 : l.type == 2 ? 1 : 0;
        // An unusable C record must leave the generated assembler line visible.
        const auto file = info.files.find(l.file);
        if (rank == 0 || l.line == 0 || l.line > 1000000 ||
            file == info.files.end() || file->second.empty()) {
            ++out.skipped;
            continue;
        }
        std::vector<unsigned long> spanIds = l.spans;
        std::sort(spanIds.begin(), spanIds.end());
        spanIds.erase(std::unique(spanIds.begin(), spanIds.end()), spanIds.end());
        for (unsigned long spanId : spanIds) {
            const auto span = info.spans.find(spanId);
            if (span == info.spans.end() || span->second.size == 0) continue;
            const auto seg = info.segs.find(span->second.seg);
            if (seg == info.segs.end()) continue;
            // Check before adding. A wrapped segment + offset can look like zero page.
            if (span->second.start > seg->second.size ||
                span->second.size > seg->second.size - span->second.start ||
                seg->second.start > 0xFFFF || span->second.start > 0xFFFF - seg->second.start) {
                ++out.skipped;
                continue;
            }
            const unsigned long first = seg->second.start + span->second.start;
            if (span->second.size > 0x10000UL - first) { ++out.skipped; continue; }
            const unsigned long last = first + span->second.size - 1;
            if (span->second.size > kMaxCoveredBytes - covered) { ++out.skipped; continue; }
            covered += span->second.size;
            for (unsigned long a = first; a <= last; ++a) {
                Owner& o = owner[a];
                if (rank > o.rank || (rank == o.rank && span->second.size < o.size))
                    o = {rank, span->second.size, static_cast<long>(i)};
            }
        }
    }
    std::ostringstream map;
    map << "# Converted by POM2 from cc65 debug information.\n";
    unsigned a = 0;
    while (a < 0x10000) {
        if (owner[a].line < 0) { ++a; continue; }
        const auto& l = info.lines[static_cast<std::size_t>(owner[a].line)];
        unsigned b = a;
        while (b + 1 < 0x10000 && owner[b + 1].line >= 0) {
            const auto& n = info.lines[static_cast<std::size_t>(owner[b + 1].line)];
            if (n.file != l.file || n.line != l.line) break;
            ++b;
        }
        map << detail::qualified(bank, a) << '-' << detail::qualified({}, b)
            << ' ' << std::quoted(info.files.at(l.file)) << ' ' << l.line << '\n';
        ++out.entries;
        if (map.tellp() > static_cast<std::streamoff>(kMaxSourceMapBytes)) {
            error = "The converted source map exceeds 4 MiB.";
            return false;
        }
        a = b + 1;
    }
    if (out.entries == 0) {
        error = "The cc65 debug file has no source lines (assemble and link with -g).";
        return false;
    }
    out.text = map.str();
    return true;
}

/// DebuggerSymbols text (`name = $0800`) for the labels of `dbg`.
inline bool toSymbols(std::string_view dbg, Conversion& out, std::string& error,
                      std::string_view bank = {})
{
    out = {}; error.clear();
    detail::Info info;
    if (!detail::parse(dbg, info, error)) return false;
    std::map<std::string, unsigned long> taken;
    std::ostringstream list;
    for (const auto& [id, sym] : info.syms) {
        (void)id;
        if (!sym.label) continue;
        std::string name;
        const bool built = detail::symbolName(info, sym, name);
        const bool valid = built && !name.empty() && name.size() <= detail::kMaxSymbolName &&
            sym.val <= 0xFFFF &&
            name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.$@:")
                == std::string::npos;
        const auto seen = taken.find(name);
        if (!valid || (seen != taken.end() && seen->second != sym.val) || taken.size() >= 65536) {
            ++out.skipped; continue;
        }
        if (seen != taken.end()) continue;           // same name, same address
        taken.emplace(name, sym.val);
        list << name << " = " << detail::qualified(bank, static_cast<unsigned>(sym.val)) << '\n';
        if (list.tellp() > static_cast<std::streamoff>(DebuggerSymbols::maxFileBytes)) {
            out = {};
            error = "The converted symbol list exceeds 4 MiB.";
            return false;
        }
        ++out.entries;
    }
    if (out.entries == 0) {
        error = "The cc65 debug file has no labels.";
        return false;
    }
    out.text = list.str();
    return true;
}

/// True when `path` names a cc65 debug file (".dbg", any case).
inline bool isDebugFilePath(std::string_view path)
{
    if (path.size() < 4) return false;
    const auto ext = path.substr(path.size() - 4);
    return ext.size() == 4 && ext[0] == '.' &&
        (ext[1] | 0x20) == 'd' && (ext[2] | 0x20) == 'b' && (ext[3] | 0x20) == 'g';
}

} // namespace pom2::cc65dbg

#endif

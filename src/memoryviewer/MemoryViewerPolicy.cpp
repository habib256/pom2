// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// MemoryViewerPolicy — see the header.

#include "MemoryViewerPolicy.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cmath>
#include <limits>

namespace pom2::memview {

const char* windowId(int index)
{
    static const char* const kIds[kViewerCount] = {
        "Memory viewer",   "Memory viewer 2", "Memory viewer 3", "Memory viewer 4",
        "Memory viewer 5", "Memory viewer 6", "Memory viewer 7", "Memory viewer 8",
    };
    return index >= 0 && index < kViewerCount ? kIds[index] : kIds[0];
}

// ── Rows ────────────────────────────────────────────────────────────────

int sanitizeRowWidth(int bytesPerRow)
{
    for (int w = kFitMin; w <= kFitMax; w *= 2)
        if (w == bytesPerRow) return w;
    return 16;
}

uint16_t alignRow(uint16_t addr, int bytesPerRow)
{
    const int bpr = sanitizeRowWidth(bytesPerRow);
    return static_cast<uint16_t>(addr & ~(bpr - 1));
}

uint16_t stepRows(uint16_t top, int rows, int bytesPerRow)
{
    const int bpr = sanitizeRowWidth(bytesPerRow);
    // Modulo 64 KiB: rows tile the address space, so this wraps from $FFF0
    // to $0000 on a row boundary and back.
    const int64_t moved = alignRow(top, bpr) + static_cast<int64_t>(rows) * bpr;
    return static_cast<uint16_t>(((moved % 0x10000L) + 0x10000L) % 0x10000L);
}

int rowChars(int bytesPerRow, int addrChars, bool text)
{
    const int bpr = sanitizeRowWidth(bytesPerRow);
    const int groups = bpr > 8 ? bpr / 8 - 1 : 0;
    return addrChars + 2 + bpr * 3 + groups + (text ? 1 + bpr : 0);
}

int fitBytesPerRow(int charsAvailable, int addrChars, bool text)
{
    int best = kFitMin;
    for (int w = kFitMin; w <= kFitMax; w *= 2)
        if (rowChars(w, addrChars, text) <= charsAvailable) best = w;
    return best;
}

uint16_t keepVisible(uint16_t top, int visibleRows, int bytesPerRow, uint16_t addr)
{
    const int bpr = sanitizeRowWidth(bytesPerRow);
    const int rows = visibleRows < 1 ? 1 : visibleRows;
    const uint16_t row = alignRow(addr, bpr);
    const uint16_t first = alignRow(top, bpr);
    // Rows from the top to the address's row, going down (mod 64 KiB).
    const int down = static_cast<int>(static_cast<uint16_t>(row - first)) / bpr;
    if (down < rows) return first;                         // on screen
    const int up = static_cast<int>(static_cast<uint16_t>(first - row)) / bpr;
    // Nearer above: it becomes the top row. Nearer below: the bottom row.
    if (up <= down - rows + 1) return row;
    return stepRows(row, -(rows - 1), bpr);
}

int wheelSteps(float& accum, float wheel, int perNotch)
{
    if (!std::isfinite(accum)) accum = 0;
    const float next = accum - wheel * static_cast<float>(perNotch);
    if (!std::isfinite(next) || static_cast<double>(next) > std::numeric_limits<int>::max() ||
        static_cast<double>(next) < std::numeric_limits<int>::min()) return 0;
    accum = next;
    const int whole = static_cast<int>(accum);   // toward zero
    accum -= static_cast<float>(whole);
    return whole;
}

// ── Selection ───────────────────────────────────────────────────────────

std::string selectionText(const Selection& s)
{
    if (!s.active) return {};
    char text[96];
    std::snprintf(text, sizeof text, "start $%04X  end $%04X  length $%04X (%d)",
                  s.first(), s.last(), static_cast<unsigned>(s.length() & 0xFFFF), s.length());
    if (s.length() == 0x10000)
        std::snprintf(text, sizeof text, "start $%04X  end $%04X  length $10000 (65536)",
                      s.first(), s.last());
    return text;
}

// ── Pointers ────────────────────────────────────────────────────────────

uint16_t wordAt(const uint8_t* view, uint16_t addr)
{
    return static_cast<uint16_t>(view[addr] | (view[static_cast<uint16_t>(addr + 1)] << 8));
}

bool followTarget(Follow follow, uint16_t pc, uint8_t sp, uint8_t zp,
                  const uint8_t* view, uint16_t& out)
{
    switch (follow) {
        case Follow::Pc: out = pc; return true;
        case Follow::Sp: out = static_cast<uint16_t>(0x0100 + sp); return true;
        case Follow::ZpPointer:
            // ($FF),Y takes its high byte from $00, not $0100 (the 6502's
            // zero-page wrap): a pointer at $FF is read that way.
            if (!view) return false;
            out = static_cast<uint16_t>(view[zp] | (view[static_cast<uint8_t>(zp + 1)] << 8));
            return true;
        case Follow::None: break;
    }
    return false;
}

void History::visit(DebugAddress from)
{
    if (!back_.empty() && back_.back() == from) { forward_.clear(); return; }
    back_.push_back(from);
    if (back_.size() > kMax) back_.erase(back_.begin());
    forward_.clear();
}

bool History::back(DebugAddress current, DebugAddress& to)
{
    if (back_.empty()) return false;
    to = back_.back();
    back_.pop_back();
    forward_.push_back(current);
    if (forward_.size() > kMax) forward_.erase(forward_.begin());
    return true;
}

bool History::forward(DebugAddress current, DebugAddress& to)
{
    if (forward_.empty()) return false;
    to = forward_.back();
    forward_.pop_back();
    back_.push_back(current);
    if (back_.size() > kMax) back_.erase(back_.begin());
    return true;
}

// ── Sources ─────────────────────────────────────────────────────────────

bool validSource(const DebugBank& s)
{
    switch (s.kind) {
        case DebugBank::Any:
        case DebugBank::Main:        return !s.index && !s.segment;
        case DebugBank::Aux:         return s.index <= 127 && !s.segment;
        case DebugBank::Language:    return !s.index && (s.segment == 1 || s.segment == 2);
        case DebugBank::AuxLanguage: return s.index <= 127 && (s.segment == 1 || s.segment == 2);
        case DebugBank::Rom:         return s.index == 0 && !s.segment;
        case DebugBank::Slot:        return s.index >= 1 && s.index <= 7 && !s.segment;
        case DebugBank::Mixed:       return s.index <= 127 && switchesOf(s).lc <= 2 && s == sourceOf(switchesOf(s), s.index);
        default:                     return false;
    }
}

bool sourceCovers(const DebugBank& s, uint16_t a)
{
    switch (s.kind) {
        case DebugBank::Any:         return true;
        case DebugBank::Main:
        case DebugBank::Aux:         return a < 0xC000;
        case DebugBank::Language:
        case DebugBank::AuxLanguage: return a >= 0xD000;
        case DebugBank::Mixed:       return a < 0xC000 || (a >= 0xD000 && switchesOf(s).lc);
        case DebugBank::Rom:         return a >= 0xC100;
        case DebugBank::Slot:
            return (a >> 8) == (0xC0u | s.index) || (a >= 0xC800 && a <= 0xCFFE);
        default:                     return false;
    }
}

namespace {
// DebugBank::Mixed: `index` the aux / RamWorks bank, `segment` these bits.
constexpr uint8_t kMixLc = 3, kMixAuxRam = 4, kMixAltzp = 8;
}

Switches switchesOf(const DebugBank& s)
{
    using Ram = Switches::Ram;
    switch (s.kind) {
        case DebugBank::Main:        return {Ram::Main, 0, false};
        case DebugBank::Aux:         return {Ram::Aux, 0, true};     // its own page zero
        case DebugBank::Language:    return {Ram::None, s.segment, false};
        case DebugBank::AuxLanguage: return {Ram::None, s.segment, true};
        case DebugBank::Mixed:
            return {s.segment & kMixAuxRam ? Ram::Aux : Ram::Main, static_cast<uint8_t>(s.segment & kMixLc),
                    (s.segment & kMixAltzp) != 0};
        default:                     return {};
    }
}

DebugBank sourceOf(const Switches& w, uint8_t auxIndex)
{
    using Ram = Switches::Ram;
    if (w.ram == Ram::None)
        return !w.lc ? DebugBank{} : w.altzp ? DebugBank{DebugBank::AuxLanguage, auxIndex, w.lc}
                                             : DebugBank{DebugBank::Language, 0, w.lc};
    // One bank alone keeps its own name.
    const bool aux = w.ram == Ram::Aux;
    if (!w.lc && aux == w.altzp) return aux ? DebugBank{DebugBank::Aux, auxIndex} : DebugBank{DebugBank::Main};
    return {DebugBank::Mixed, aux || w.altzp ? auxIndex : uint8_t{0},
            static_cast<uint8_t>(w.lc | (aux ? kMixAuxRam : 0) | (w.altzp ? kMixAltzp : 0))};
}

DebugBank sourcePart(const DebugBank& s, uint16_t a)
{
    if (s.kind != DebugBank::Mixed) return s;
    // As Memory::iieReadFromAux and the language card route a read: ALTZP
    // moves $0000-$01FF and the card, RAMRD $0200-$BFFF. 80STORE is no box:
    // the CPU view shows what it does.
    const Switches w = switchesOf(s);
    if (a >= 0xD000 && w.lc)
        return w.altzp ? DebugBank{DebugBank::AuxLanguage, s.index, w.lc} : DebugBank{DebugBank::Language, 0, w.lc};
    const bool aux = a < 0x0200 ? w.altzp : w.ram == Switches::Ram::Aux;
    return aux ? DebugBank{DebugBank::Aux, s.index} : DebugBank{DebugBank::Main};
}

bool usesAux(const DebugBank& s)
{
    return s.kind == DebugBank::Aux || s.kind == DebugBank::AuxLanguage ||
           (s.kind == DebugBank::Mixed && (s.segment & (kMixAuxRam | kMixAltzp)));
}

std::string sourceText(const DebugBank& s)
{
    if (s.kind != DebugBank::Mixed) return s.text();
    const Switches w = switchesOf(s);
    const bool aux = w.ram == Switches::Ram::Aux;
    const std::string index = std::to_string(s.index);
    std::string text = aux ? "aux" + index : "main";
    if (w.lc) text += "+lc" + std::to_string(w.lc);
    if (!w.altzp) return w.lc ? text : text + "+mainzp";
    return text + "+altzp" + (aux || !s.index ? "" : index);   // the bank ALTZP takes
}

bool parseSource(std::string_view text, DebugBank& out)
{
    DebugBank bank;
    if (DebugBank::parse(text, bank)) {
        if (!validSource(bank)) return false;
        out = bank;
        return true;
    }
    // The mixes are few: the one whose name this is.
    using Ram = Switches::Ram;
    for (const Ram ram : {Ram::Main, Ram::Aux})
        for (uint8_t lc = 0; lc <= 2; ++lc)
            for (const bool altzp : {false, true})
                for (int index = 0; index <= 127; ++index) {
                    const DebugBank s = sourceOf({ram, lc, altzp}, static_cast<uint8_t>(index));
                    if (s.kind == DebugBank::Mixed && sourceText(s) == text) { out = s; return true; }
                    if (!usesAux(s)) break;
                }
    return false;
}

DebugBank sourceFor(DebugAddress at, const DebugBank& current)
{
    const DebugBank cpu{};
    const DebugAddress cell = physicalCell(at);
    if (!namesCell(at)) return cpu;                   // e.g. lc0 has no $D000 bank
    if (cell.addr != at.addr) return cpu;              // an A15 spelling: the CPU's address
    if (at.bank.kind != DebugBank::Any && current.kind != DebugBank::Any && sourceCovers(current, at.addr) &&
        physicalCell({at.addr, sourceBankAt(current, at.addr)}) == cell) return current;   // shown already
    DebugBank b = cell.bank;
    if ((b.kind == DebugBank::Language || b.kind == DebugBank::AuxLanguage) && b.segment == 0)
        b.segment = switchesOf(current).lc == 2 ? 2 : 1;      // the shared 8 KB, under either $D000 bank
    return validSource(b) && sourceCovers(b, at.addr) ? b : cpu;
}

uint16_t sourceFirst(const DebugBank& s)
{
    switch (s.kind) {
        case DebugBank::Language:
        case DebugBank::AuxLanguage: return 0xD000;
        case DebugBank::Rom:         return 0xD000;   // a ][ has none below
        case DebugBank::Slot:        return static_cast<uint16_t>(0xC000 | (s.index << 8));
        default:                     return 0x0000;
    }
}

DebugBank sourceBankAt(const DebugBank& s, uint16_t a)
{
    DebugBank b = sourcePart(s, a);
    if ((b.kind == DebugBank::Language || b.kind == DebugBank::AuxLanguage) && a >= 0xE000)
        b.segment = 0;    // $E000-$FFFF is one bank: the debugger calls it lc0
    return b;
}

bool readable(const DebugBank& source, const uint8_t* known, uint16_t addr)
{
    return sourceCovers(source, addr) && (!known || known[addr]) &&
           (source.kind != DebugBank::Any || addr < 0xC000 || addr >= 0xC100);
}

bool findBytes(const uint8_t* bytes, const uint8_t* known, const DebugBank& source,
               const std::vector<uint8_t>& needle, bool appleText, uint16_t start,
               bool backwards, uint16_t& result)
{
    constexpr int kAddressCount = 0x10000;
    if (!bytes || needle.empty() || needle.size() > kAddressCount) return false;
    const uint8_t mask = appleText ? 0x7F : 0xFF;
    const int step = backwards ? -1 : 1;
    for (int n = 0; n < kAddressCount; ++n) {
        const auto addr = static_cast<uint16_t>(start + n * step);
        if (addr + needle.size() > kAddressCount) continue;
        std::size_t i = 0;
        for (; i < needle.size(); ++i) {
            const auto cell = static_cast<uint16_t>(addr + i);
            if (!readable(source, known, cell) || (bytes[cell] & mask) != (needle[i] & mask)) break;
        }
        if (i == needle.size()) { result = addr; return true; }
    }
    return false;
}

uint16_t languageCardCell(const DebugBank& s, uint16_t a)
{
    if (a >= 0xE000 || a < 0xD000) return a;
    return static_cast<uint16_t>(s.segment == 1 ? a - 0x1000 : a);
}

std::string sourceLabel(const DebugBank& s)
{
    switch (s.kind) {
        case DebugBank::Any:         return "CPU view";
        case DebugBank::Main:        return "main RAM";
        case DebugBank::Aux:         return "aux bank " + std::to_string(s.index);
        case DebugBank::Language:    return "LC bank " + std::to_string(s.segment) + " (main)";
        case DebugBank::AuxLanguage:
            return "LC bank " + std::to_string(s.segment) + " (aux " + std::to_string(s.index) + ")";
        case DebugBank::Rom:         return "ROM";
        case DebugBank::Slot:        return "slot " + std::to_string(s.index) + " ROM";
        default:                     return sourceText(s);
    }
}

bool editable(const DebugBank& s, uint16_t a)
{
    return s.kind == DebugBank::Any && (a < 0xC000 || a >= 0xD000);
}

// ── Text ────────────────────────────────────────────────────────────────

TextStyle appleTextStyle(uint8_t byte, bool altCharset)
{
    // [B] Apple IIe Technical Reference Manual (1985) table 2-4 / Sather,
    // Understanding the Apple IIe, table 8.2: $00-$3F inverse, $40-$7F
    // flashing (primary set), $80-$FF normal; the alternate set shows
    // MouseText at $40-$5F and inverse lowercase at $60-$7F.
    if (byte & 0x80) return TextStyle::Normal;
    if (byte < 0x40) return TextStyle::Inverse;
    if (!altCharset) return TextStyle::Flash;
    return byte < 0x60 ? TextStyle::MouseText : TextStyle::Inverse;
}

// ── Changed ─────────────────────────────────────────────────────────────

void ChangeTracker::observe(const uint8_t* view, bool running, uint64_t cycles)
{
    constexpr std::size_t n = 0x10000;
    if (!primed_) {
        now_.assign(view, view + n);
        before_ = stopped_ = now_;
        highlightFrames_.assign(n, 0);
        stopCycles_ = cycles;
        running_ = running;
        primed_ = true;
        return;
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (view[i] != now_[i]) highlightFrames_[i] = kRunningFrames;
        else if (highlightFrames_[i]) --highlightFrames_[i];
    }
    now_.assign(view, view + n);
    running_ = running;
    if (!running && cycles != stopCycles_) {     // stopped somewhere new
        before_ = stopped_;
        stopped_ = now_;
        stopCycles_ = cycles;
    }
}

bool ChangeTracker::changed(uint16_t addr) const
{
    if (!primed_) return false;
    if (running_) return highlightFrames_[addr] != 0;
    return now_[addr] != before_[addr];
}

void Comparison::capture(const uint8_t* view, const uint8_t* known, DebugBank source, Selection selection)
{
    if (!view) return;
    source_ = source;
    range_ = selection.active ? selection : Selection{true, 0x0000, 0xFFFF};
    const uint16_t first = range_.first();
    const int length = range_.length();
    saved_.assign(view + first, view + first + length);
    known_.resize(saved_.size());
    for (int i = 0; i < length; ++i)
        known_[static_cast<std::size_t>(i)] = readable(source, known, static_cast<uint16_t>(first + i));
    changed_.clear();
}

void Comparison::refresh(const uint8_t* view, const uint8_t* known, DebugBank source)
{
    changed_.clear();
    if (!view || !appliesTo(source)) return;
    const uint16_t first = range_.first();
    for (std::size_t i = 0; i < saved_.size(); ++i) {
        const auto addr = static_cast<uint16_t>(first + i);
        if (known_[i] && view[addr] != saved_[i] && readable(source, known, addr)) changed_.push_back(addr);
    }
}

void Comparison::clear()
{
    saved_.clear();
    known_.clear();
    changed_.clear();
    range_ = {};
}

std::optional<uint8_t> Comparison::previousValue(uint16_t addr) const
{
    if (!std::binary_search(changed_.begin(), changed_.end(), addr)) return std::nullopt;
    return saved_[static_cast<std::size_t>(addr - range_.first())];
}

std::optional<uint16_t> Comparison::next(uint16_t from, bool backwards) const
{
    if (changed_.empty()) return std::nullopt;
    if (backwards) {
        const auto pos = std::lower_bound(changed_.begin(), changed_.end(), from);
        return pos == changed_.begin() ? changed_.back() : *(pos - 1);
    }
    const auto pos = std::upper_bound(changed_.begin(), changed_.end(), from);
    return pos == changed_.end() ? changed_.front() : *pos;
}

// ── The pool ────────────────────────────────────────────────────────────

bool ViewerSettings::operator==(const ViewerSettings& o) const
{
    return mode == o.mode && source == o.source && addr == o.addr && width == o.width &&
           text == o.text && follow == o.follow && zp == o.zp;
}

int firstClosed(const std::array<bool, kViewerCount>& open)
{
    for (int i = 0; i < kViewerCount; ++i)
        if (!open[static_cast<std::size_t>(i)]) return i;
    return -1;
}

int showTarget(const std::array<bool, kViewerCount>& open, int lastFocused)
{
    if (lastFocused >= 0 && lastFocused < kViewerCount && open[static_cast<std::size_t>(lastFocused)])
        return lastFocused;
    for (int i = 0; i < kViewerCount; ++i)
        if (open[static_cast<std::size_t>(i)]) return i;
    return -1;
}

namespace {

const char* followName(Follow f)
{
    switch (f) {
        case Follow::Pc:        return "pc";
        case Follow::Sp:        return "sp";
        case Follow::ZpPointer: return "zp";
        case Follow::None:      break;
    }
    return "none";
}

bool parseHex(std::string_view s, unsigned max, unsigned& out)
{
    if (s.empty()) return false;
    unsigned v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v, 16);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size() || v > max) return false;
    out = v;
    return true;
}

std::vector<std::string_view> split(std::string_view s, char sep)
{
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i)
        if (i == s.size() || s[i] == sep) {
            parts.push_back(s.substr(start, i - start));
            start = i + 1;
        }
    return parts;
}

bool parseEntry(std::string_view fields, ViewerSettings& out)
{
    const std::vector<std::string_view> f = split(fields, ',');
    if (f.size() < 7) return false;
    ViewerSettings v;
    if (f[0] == "hex") v.mode = Mode::Hex;
    else if (f[0] == "code") v.mode = Mode::Code;
    else return false;
    if (!parseSource(f[1], v.source)) return false;
    unsigned n = 0;
    if (!parseHex(f[2], 0xFFFF, n)) return false;
    v.addr = static_cast<uint16_t>(n);
    int width = -1;
    const auto r = std::from_chars(f[3].data(), f[3].data() + f[3].size(), width, 10);
    if (r.ec != std::errc{} || r.ptr != f[3].data() + f[3].size()) return false;
    if (width != 0 && sanitizeRowWidth(width) != width) return false;
    v.width = width;
    if (f[4] != "0" && f[4] != "1") return false;
    v.text = f[4] == "1";
    if (f[5] == "none") v.follow = Follow::None;
    else if (f[5] == "pc") v.follow = Follow::Pc;
    else if (f[5] == "sp") v.follow = Follow::Sp;
    else if (f[5] == "zp") v.follow = Follow::ZpPointer;
    else return false;
    if (!parseHex(f[6], 0xFF, n)) return false;
    v.zp = static_cast<uint8_t>(n);
    out = v;
    return true;
}

} // namespace

std::string serialize(const ViewerArray& viewers)
{
    std::string out;
    const ViewerSettings def{};
    for (int i = 0; i < kViewerCount; ++i) {
        const ViewerSettings& v = viewers[static_cast<std::size_t>(i)];
        if (v == def) continue;
        char entry[96];
        std::snprintf(entry, sizeof entry, "%d:%s,%s,%04X,%d,%d,%s,%02X", i + 1,
                      v.mode == Mode::Code ? "code" : "hex", sourceText(v.source).c_str(), v.addr,
                      v.width, v.text ? 1 : 0, followName(v.follow), v.zp);
        if (!out.empty()) out += ';';
        out += entry;
    }
    return out;
}

ViewerArray parse(std::string_view text)
{
    ViewerArray out{};
    for (std::string_view entry : split(text, ';')) {
        const std::size_t colon = entry.find(':');
        if (colon == std::string_view::npos) continue;
        int index = 0;
        const std::string_view number = entry.substr(0, colon);
        const auto r = std::from_chars(number.data(), number.data() + number.size(), index, 10);
        if (r.ec != std::errc{} || r.ptr != number.data() + number.size() ||
            index < 1 || index > kViewerCount) continue;
        ViewerSettings v;
        if (parseEntry(entry.substr(colon + 1), v)) out[static_cast<std::size_t>(index - 1)] = v;
    }
    return out;
}

} // namespace pom2::memview

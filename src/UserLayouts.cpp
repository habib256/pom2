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

// UserLayouts — see UserLayouts.h for what and why.

#include "UserLayouts.h"

#include "AtomicFileReplace.h"
#include "Utf8Path.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string_view>
#include <system_error>
#include <utility>

namespace pom2::layouts {

namespace {

/// The line that ends the header; everything after it is ImGui's text.
/// ImGui's own section headers are "[Type][Name]", two bracket pairs, so a
/// one-pair marker cannot be mistaken for one of them.
constexpr const char* kIniMarker = "[imgui.ini]";
constexpr const char* kMagicKey  = "pom2_layout";
constexpr int         kFormat    = 1;

char asciiLower(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool isAsciiAlnum(unsigned char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/// Byte length of the UTF-8 sequence starting at s[i], or 0 when it is not
/// a valid one (stray continuation byte, truncated sequence, overlong lead).
std::size_t utf8Length(const std::string& s, std::size_t i)
{
    const auto b = static_cast<unsigned char>(s[i]);
    std::size_t n = 0;
    if (b < 0x80)                n = 1;
    else if (b >= 0xC2 && b <= 0xDF) n = 2;
    else if (b >= 0xE0 && b <= 0xEF) n = 3;
    else if (b >= 0xF0 && b <= 0xF4) n = 4;
    else return 0;
    if (i + n > s.size()) return 0;
    for (std::size_t k = 1; k < n; ++k)
        if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return 0;
    if (n >= 3) {
        const auto second = static_cast<unsigned char>(s[i + 1]);
        if ((b == 0xE0 && second < 0xA0) || (b == 0xED && second >= 0xA0) ||
            (b == 0xF0 && second < 0x90) || (b == 0xF4 && second >= 0x90)) return 0;
    }
    return n;
}

/// U+00C0..U+00FF folded to ASCII for a slug; "" = not a letter (× and ÷),
/// which becomes a separator like any other punctuation.
const char* const kLatin1Fold[64] = {
    "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",
    "d", "n", "o", "o", "o", "o", "o", "",  "o", "u", "u", "u", "u", "y", "th", "ss",
    "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",
    "d", "n", "o", "o", "o", "o", "o", "",  "o", "u", "u", "u", "u", "y", "th", "y",
};

bool isWindowsReservedStem(const std::string& s)
{
    // Reserved on Windows whatever the extension: "con.pom2layout" cannot be
    // created there.
    static const char* const kReserved[] = {
        "con", "prn", "aux", "nul",
        "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
        "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9",
    };
    for (const char* r : kReserved)
        if (s == r) return true;
    return false;
}

std::string trimSpaces(const std::string& s)
{
    std::size_t b = 0, e = s.size();
    while (b < e && s[b] == ' ') ++b;
    while (e > b && s[e - 1] == ' ') --e;
    return s.substr(b, e - b);
}

/// The key names are compared and sorted by: ASCII lower-cased, Latin-1
/// letters folded to their base ("Écran" → "ecran"), anything else as is.
/// A byte comparison would put every accented initial after 'z' (std::string
/// compares as unsigned char) and make "Écran" and "écran" two layouts.
std::string foldKey(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        const std::size_t n = utf8Length(s, i);
        const auto b = static_cast<unsigned char>(s[i]);
        if (n == 2 && b == 0xC3 && *kLatin1Fold[static_cast<unsigned char>(s[i + 1]) - 0x80]) {
            out += kLatin1Fold[static_cast<unsigned char>(s[i + 1]) - 0x80];
        } else if (n == 2 && b == 0xC5 &&
                   (static_cast<unsigned char>(s[i + 1]) == 0x92 ||
                    static_cast<unsigned char>(s[i + 1]) == 0x93)) {
            out += "oe";
        } else if (n <= 1) {
            out.push_back(asciiLower(s[i]));
        } else {
            out.append(s, i, n);
        }
        i += n ? n : 1;
    }
    return out;
}

int decimalField(std::string_view text)
{
    int value = 0;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end ? value : 0;
}

bool parseHexId(std::string_view text, uint32_t& id)
{
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, id, 16);
    return result.ec == std::errc{} && result.ptr == end;
}

std::size_t findHeader(const std::string& ini, std::string_view header, std::size_t start = 0)
{
    for (auto at = ini.find(header, start); at != std::string::npos;
         at = ini.find(header, at + header.size())) {
        if (at != 0 && ini[at - 1] != '\n') continue;
        auto end = at + header.size();
        if (end < ini.size() && ini[end] == '\r') ++end;
        if (end == ini.size() || ini[end] == '\n') return at;
    }
    return std::string::npos;
}

// ImGui's text, cut into lines and sections the way ImGui's reader cuts it
// (LoadIniSettingsFromMemory and ImHashStr @ b334d19b). The dock-tree checks
// must see every node ImGui will: read more strictly, a damaged tree under
// lone CRs or `[Docking] [Data]` passed as sound and hung or crashed the
// launch (2026-12-23).

/// One line: `text` as ImGui's handlers see it, `raw` with its line end.
struct IniLine { std::string_view text, raw; };

/// A line ends at LF or at CR; CR LF is one end here (ImGui skips the empty
/// line between them).
std::vector<IniLine> iniLines(std::string_view ini)
{
    std::vector<IniLine> out;
    for (std::size_t pos = 0; pos < ini.size();) {
        const std::size_t end = std::min(ini.find_first_of("\r\n", pos), ini.size());
        std::size_t next = std::min(end + 1, ini.size());
        if (end + 1 < ini.size() && ini[end] == '\r' && ini[end + 1] == '\n') ++next;
        out.push_back({ini.substr(pos, end - pos), ini.substr(pos, next - pos)});
        pos = next;
    }
    return out;
}

/// The section a line belongs to: `[Type][Name]`, anything allowed between
/// the first `]` and the next `[`. Names are C strings to ImGui (a NUL ends
/// them), and its hash of the type starts again after each `###`.
struct IniSection {
    std::string_view type, name;

    /// Takes `line` when it is a header line; one that names no section leaves
    /// the last one in force, as in ImGui.
    bool read(std::string_view line)
    {
        if (line.size() < 2 || line.front() != '[' || line.back() != ']') return false;
        const auto inner = line.substr(1, line.size() - 2);
        const auto close = inner.find(']');
        const auto open = close == std::string_view::npos ? close : inner.find('[', close + 1);
        if (open == std::string_view::npos) return true;
        const auto cString = [](std::string_view s) { return s.substr(0, s.find('\0')); };
        type = cString(inner.substr(0, close));
        for (auto at = type.find("###"); at != std::string_view::npos; at = type.find("###"))
            type.remove_prefix(at + 3);
        name = cString(inner.substr(open + 1));
        return true;
    }
    bool dockData() const { return type == "Docking" && name == "Data"; }
};

} // namespace

std::string sanitizeName(const std::string& raw)
{
    std::string clean;
    clean.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size();) {
        const std::size_t n = utf8Length(raw, i);
        if (n == 0) { ++i; continue; }                 // invalid UTF-8: dropped
        const auto b = static_cast<unsigned char>(raw[i]);
        if (n == 1 && (b < 0x20 || b == 0x7F)) {       // control: a space
            clean.push_back(' ');
        } else if (n == 1 && b == '#' && !clean.empty() && clean.back() == '#') {
            // "##" would make ImGui show only what precedes it.
        } else {
            clean.append(raw, i, n);
        }
        i += n;
    }
    clean = trimSpaces(clean);
    // Cut on a code-point boundary. `clean` is valid UTF-8 by now, so the
    // walk only has to stop before the sequence that would overflow.
    std::string out;
    for (std::size_t i = 0; i < clean.size();) {
        const std::size_t n = utf8Length(clean, i);
        if (n == 0 || out.size() + n > kMaxNameBytes) break;
        out.append(clean, i, n);
        i += n;
    }
    return trimSpaces(out);
}

bool sameName(const std::string& a, const std::string& b)
{
    const std::string sa = sanitizeName(a), sb = sanitizeName(b);
    return !sa.empty() && foldKey(sa) == foldKey(sb);
}

std::string slugFor(const std::string& name)
{
    std::string out;
    bool pendingDash = false;
    auto emit = [&](const char* letters) {
        if (pendingDash && !out.empty()) out.push_back('-');
        pendingDash = false;
        out += letters;
    };
    for (std::size_t i = 0; i < name.size() && out.size() < kMaxSlugBytes;) {
        const auto b = static_cast<unsigned char>(name[i]);
        const std::size_t n = utf8Length(name, i);
        if (n == 1 && isAsciiAlnum(b)) {
            const char one[2] = { asciiLower(static_cast<char>(b)), '\0' };
            emit(one);
        } else if (n == 2 && b == 0xC3) {
            // C3 80..BF is U+00C0..U+00FF: the continuation byte indexes the table.
            const auto cont = static_cast<unsigned char>(name[i + 1]);
            const char* fold = kLatin1Fold[cont - 0x80];
            if (*fold) emit(fold); else pendingDash = true;
        } else if (n == 2 && b == 0xC5 &&
                   (static_cast<unsigned char>(name[i + 1]) == 0x92 ||
                    static_cast<unsigned char>(name[i + 1]) == 0x93)) {
            emit("oe");                                 // Œ / œ ("cœur")
        } else {
            pendingDash = true;
        }
        i += n ? n : 1;
    }
    if (out.size() > kMaxSlugBytes) out.resize(kMaxSlugBytes);
    while (!out.empty() && out.back() == '-') out.pop_back();
    if (out.empty()) out = "layout";
    if (isWindowsReservedStem(out)) out += "-layout";
    return out;
}

bool isValidSlug(const std::string& slug)
{
    if (slug.empty() || slug.size() > kMaxSlugBytes + 12) return false;
    if (slug.front() == '-' || slug.front() == '_') return false;
    for (const char c : slug)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    return !isWindowsReservedStem(slug);
}

std::string serialize(const Snapshot& s)
{
    std::ostringstream o;
    o << "# POM2 layout (View > Layout). Written by POM2; safe to delete.\n";
    o << kMagicKey << '=' << kFormat << '\n';
    o << "name=" << sanitizeName(s.name) << '\n';
    o << "panels=";
    for (std::size_t i = 0; i < s.openPanels.size(); ++i)
        o << (i ? " " : "") << s.openPanels[i];
    o << '\n';
    o << "monitor_frame=" << (s.monitorFrame ? 1 : 0) << '\n';
    o << "page_monitor_split=" << (s.pageMonitorSplit ? 1 : 0) << '\n';
    o << "page_monitor_vertical=" << (s.pageMonitorVertical ? 1 : 0) << '\n';
    if (s.windowW > 0 && s.windowH > 0)
        o << "window=" << s.windowW << 'x' << s.windowH << '\n';
    o << kIniMarker << '\n';
    o << s.imguiIni;
    return o.str();
}

bool parse(const std::string& text, Snapshot& out, std::string& err)
{
    Snapshot s;
    bool magic = false, marker = false;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t eol = text.find('\n', pos);
        const std::size_t next = (eol == std::string::npos) ? text.size() : eol + 1;
        std::string line = text.substr(pos, (eol == std::string::npos ? text.size() : eol) - pos);
        pos = next;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == kIniMarker) { marker = true; break; }
        if (line.empty() || line[0] == '#') continue;
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == kMagicKey) {
            const int v = decimalField(value);
            if (v < 1) { err = "not a POM2 layout file"; return false; }
            if (v > kFormat) { err = "made by a newer POM2"; return false; }
            magic = true;
        } else if (key == "name") {
            s.name = sanitizeName(value);
        } else if (key == "panels") {
            std::istringstream in(value);
            std::string id;
            while (in >> id) s.openPanels.push_back(id);
        } else if (key == "monitor_frame") {
            s.monitorFrame = value == "1";
        } else if (key == "page_monitor_split") {
            s.pageMonitorSplit = value == "1";
        } else if (key == "page_monitor_vertical") {
            s.pageMonitorVertical = value == "1";
        } else if (key == "window") {
            const std::size_t x = value.find('x');
            if (x != std::string::npos) {
                const int w = decimalField(std::string_view(value).substr(0, x));
                const int h = decimalField(std::string_view(value).substr(x + 1));
                // A size no window manager would honour is not a size.
                if (w >= 200 && h >= 150 && w <= 16384 && h <= 16384) {
                    s.windowW = w;
                    s.windowH = h;
                }
            }
        }
    }
    if (!magic)  { err = "not a POM2 layout file"; return false; }
    if (!marker) { err = "the file holds no window arrangement"; return false; }
    s.imguiIni = text.substr(pos);
    if (s.imguiIni.find('[') == std::string::npos) {
        err = "the file holds no window arrangement";
        return false;
    }
    if (!dockTreeIsSound(s.imguiIni)) {
        err = "its window arrangement is damaged (a file cut short or edited?)";
        return false;
    }
    out = std::move(s);
    return true;
}

bool readDockLine(std::string_view line, DockLine& out)
{
    // sscanf needs a terminated string; the formats are ImGui's, so what it
    // reads and what it skips are the same here (the comment in the header).
    const std::string text(line);
    const char* p = text.c_str();
    const auto blanks = [&p] { while (*p == ' ' || *p == '\t') ++p; };
    blanks();
    if (std::strncmp(p, "DockNode", 8) == 0) p += 8;
    else if (std::strncmp(p, "DockSpace", 9) == 0) p += 9;
    else return false;
    blanks();
    unsigned id = 0, parent = 0, window = 0;
    int x = 0, y = 0, n = 0;
    char axis = 0;
    if (std::sscanf(p, "ID=0x%08X%n", &id, &n) != 1) return false;
    p += n;
    if (std::sscanf(p, " Parent=0x%08X%n", &parent, &n) == 1) { p += n; if (!parent) return false; }
    if (std::sscanf(p, " Window=0x%08X%n", &window, &n) == 1) { p += n; if (!window) return false; }
    if (parent) {
        if (std::sscanf(p, " SizeRef=%i,%i%n", &x, &y, &n) == 2) p += n;
    } else {
        if (std::sscanf(p, " Pos=%i,%i%n", &x, &y, &n) != 2) return false;
        p += n;
        if (std::sscanf(p, " Size=%i,%i%n", &x, &y, &n) != 2) return false;
        p += n;
    }
    out.id = id;
    out.parent = parent;
    out.split = std::sscanf(p, " Split=%c", &axis) == 1 && (axis == 'X' || axis == 'Y');
    return true;
}

bool dockTreeIsSound(const std::string& ini)
{
    struct Node { bool split = false; int children = 0; };
    std::map<uint32_t, Node> nodes;
    IniSection section;
    for (const IniLine& line : iniLines(ini)) {
        if (section.read(line.text) || !section.dockData()) continue;
        DockLine node;
        if (!readDockLine(line.text, node)) continue;  // what ImGui skips is no node
        if (node.id == 0 || nodes.count(node.id)) return false;
        if (node.parent) {
            const auto above = nodes.find(node.parent);
            if (above == nodes.end() || ++above->second.children > 2) return false;
        }
        nodes[node.id].split = node.split;
    }
    return std::all_of(nodes.begin(), nodes.end(),
                       [](const auto& n) { return n.second.children == (n.second.split ? 2 : 0); });
}

std::string dropDamagedDocking(const std::string& ini)
{
    if (dockTreeIsSound(ini)) return ini;
    std::string out;
    out.reserve(ini.size());
    IniSection section;
    for (const IniLine& line : iniLines(ini)) {
        section.read(line.text);
        if (section.type == "Docking" || line.text.rfind("DockId=", 0) == 0) continue;
        out += line.raw;
    }
    return out;
}

std::string renameLegacyWindows(const std::string& ini)
{
    struct Rename { const char* was; const char* now; };
    static const Rename kRenames[] = {
        {"[Window][CRT Settings (Composite NTSC)]", "[Window][CRT Settings]"},
    };
    std::string out = ini;
    for (const Rename& r : kRenames) {
        const std::string was = r.was, now = r.now;
        // The present name already has a section: the old one is a leftover
        // (both could be there after a downgrade and an upgrade); keep the
        // present one and leave the old to be forgotten.
        if (findHeader(out, now) != std::string::npos) continue;
        for (auto at = findHeader(out, was); at != std::string::npos;
             at = findHeader(out, was, at + now.size())) {
            out.replace(at, was.size(), now);
        }
    }
    return out;
}

std::string dropDanglingDockIds(const std::string& ini)
{
    const std::vector<IniLine> lines = iniLines(ini);

    // Pass 1: the nodes the text defines, in lines ImGui itself reads
    // (readDockLine): a line it skips defines nothing, and a window docked
    // into it would reach a node ImGui never built.
    std::set<uint32_t> nodes;
    IniSection section;
    for (const IniLine& line : lines) {
        if (section.read(line.text) || !section.dockData()) continue;
        DockLine node;
        if (readDockLine(line.text, node) && node.id != 0) nodes.insert(node.id);
    }

    // Pass 2: drop a window's DockId when its node is not among them.
    std::string out;
    out.reserve(ini.size() + 1);
    section = {};
    for (const IniLine& line : lines) {
        if (!section.read(line.text) && section.type == "Window" &&
            line.text.rfind("DockId=0x", 0) == 0) {
            const auto field = line.text.substr(9);
            uint32_t id = 0;
            if (!parseHexId(field.substr(0, field.find(',')), id) || nodes.count(id) == 0) continue;
        }
        out += line.raw;
    }
    if (!out.empty() && out.back() != '\n' && out.back() != '\r') out += '\n';
    return out;
}

void sortEntries(std::vector<Entry>& entries)
{
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        const std::string la = foldKey(a.name), lb = foldKey(b.name);
        if (la != lb) return la < lb;
        return a.slug < b.slug;
    });
}

std::string uniqueSlug(const std::string& name, const std::vector<Entry>& existing)
{
    const std::string base = slugFor(name);
    std::string candidate = base;
    for (int n = 2; findBySlug(existing, candidate) != nullptr; ++n)
        candidate = base + "-" + std::to_string(n);
    return candidate;
}

const Entry* findByName(const std::vector<Entry>& entries, const std::string& name)
{
    for (const Entry& e : entries)
        if (sameName(e.name, name)) return &e;
    return nullptr;
}

const Entry* findBySlug(const std::vector<Entry>& entries, const std::string& slug)
{
    for (const Entry& e : entries)
        if (e.slug == slug) return &e;
    return nullptr;
}

NameCheck checkName(const std::vector<Entry>& entries, const std::string& candidate,
                    const std::string& selfSlug)
{
    if (sanitizeName(candidate).empty()) return NameCheck::Empty;
    const Entry* same = findByName(entries, candidate);
    if (!same || same->slug == selfSlug) return NameCheck::Ok;
    return selfSlug.empty() ? NameCheck::Replaces : NameCheck::TakenByOther;
}

// ── Store ────────────────────────────────────────────────────────────────

std::filesystem::path Store::pathFor(const std::string& stem) const
{
    return dir_ / pom2::fsPath(stem + kExtension);
}

bool Store::readFile(const std::filesystem::path& p, std::string& text,
                     std::string& err) const
{
    std::error_code ec;
    const auto size = std::filesystem::file_size(p, ec);
    if (ec) { err = "cannot read " + pom2::utf8(p.filename()); return false; }
    if (size > kMaxFileBytes) { err = pom2::utf8(p.filename()) + " is too large to be a layout"; return false; }
    std::ifstream in(p, std::ios::binary);
    if (!in) { err = "cannot open " + pom2::utf8(p.filename()); return false; }
    std::ostringstream buf;
    buf << in.rdbuf();
    text = buf.str();
    return true;
}

bool Store::writeText(const std::filesystem::path& p, const std::string& text,
                      std::string& err, bool replaceExisting)
{
    std::error_code ec;
    if (text.size() > kMaxFileBytes) { err = "layout exceeds the maximum file size"; return false; }
    std::filesystem::create_directories(dir_, ec);
    if (ec) { err = "cannot create " + pom2::utf8(dir_) + ": " + ec.message(); return false; }
    if (!writeFileAtomic(p, text.data(), text.size(), ec, replaceExisting)) {
        err = "cannot write " + pom2::utf8(p) + ": " + ec.message();
        return false;
    }
    return true;
}

std::vector<Entry> Store::list() const
{
    std::vector<Entry> out;
    if (!usable()) return out;
    std::error_code ec;
    std::filesystem::directory_iterator it(dir_, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        const std::filesystem::path& p = it->path();
        if (p.extension() != pom2::fsPath(kExtension)) continue;
        const std::string stem = pom2::utf8(p.stem());
        if (!isValidSlug(stem)) continue;             // "_previous", junk, a hand-made name
        std::error_code tec;
        if (!it->is_regular_file(tec) || tec) continue;
        if (it->file_size(tec) > kMaxFileBytes || tec) continue;
        // The header only: a menu does not need every file's ImGui text.
        std::ifstream in(p, std::ios::binary);
        if (!in) continue;
        std::string line, name;
        bool magic = false, marker = false;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line == kIniMarker) { marker = true; break; }
            if (line.rfind(std::string(kMagicKey) + "=", 0) == 0) {
                const int v = decimalField(std::string_view(line).substr(std::char_traits<char>::length(kMagicKey) + 1));
                if (v < 1 || v > kFormat) break;
                magic = true;
            } else if (line.rfind("name=", 0) == 0) {
                name = sanitizeName(line.substr(5));
            }
        }
        if (!magic || !marker) continue;
        // parse() requires a section in the saved ImGui arrangement.
        char c;
        while (in.get(c) && c != '[') {}
        if (!in) continue;
        out.push_back({name.empty() ? stem : name, stem});
    }
    sortEntries(out);
    return out;
}

bool Store::load(const std::string& slug, Snapshot& out, std::string& err) const
{
    if (!usable()) { err = "no configuration directory"; return false; }
    if (!isValidSlug(slug)) { err = "no layout called \"" + slug + "\""; return false; }
    std::string text;
    if (!readFile(pathFor(slug), text, err)) return false;
    if (!parse(text, out, err)) return false;
    if (out.name.empty()) out.name = slug;
    return true;
}

bool Store::save(const Snapshot& s, std::string& slugOut, std::string& err)
{
    if (!usable()) { err = "no configuration directory"; return false; }
    Snapshot copy = s;
    copy.name = sanitizeName(s.name);
    if (copy.name.empty()) { err = "a layout needs a name"; return false; }
    const std::vector<Entry> entries = list();
    const Entry* same = findByName(entries, copy.name);
    const std::string slug = same ? same->slug : uniqueSlug(copy.name, entries);
    if (!writeText(pathFor(slug), serialize(copy), err, same != nullptr)) return false;
    slugOut = slug;
    return true;
}

bool Store::rename(const std::string& slug, const std::string& newName,
                   std::string& newSlugOut, std::string& err)
{
    Snapshot s;
    if (!load(slug, s, err)) return false;
    const std::string name = sanitizeName(newName);
    std::vector<Entry> entries = list();
    switch (checkName(entries, name, slug)) {
        case NameCheck::Empty:        err = "a layout needs a name"; return false;
        case NameCheck::TakenByOther: err = "another layout is already called \"" + name + "\"";
                                      return false;
        case NameCheck::Ok:
        case NameCheck::Replaces:     break;
    }
    s.name = name;
    // The file follows the name, unless the new name makes the same slug
    // ("laptop" → "Laptop"): then it is rewritten in place.
    entries.erase(std::remove_if(entries.begin(), entries.end(),
                                 [&](const Entry& e) { return e.slug == slug; }),
                  entries.end());
    std::string target = slugFor(name);
    if (target != slug) target = uniqueSlug(name, entries);
    if (!writeText(pathFor(target), serialize(s), err, target == slug)) return false;
    if (target != slug) {
        std::error_code ec;
        std::filesystem::remove(pathFor(slug), ec);   // the new file is safe already
    }
    newSlugOut = target;
    return true;
}

bool Store::remove(const std::string& slug, std::string& err)
{
    if (!usable()) { err = "no configuration directory"; return false; }
    if (!isValidSlug(slug)) { err = "no layout called \"" + slug + "\""; return false; }
    std::error_code ec;
    if (!std::filesystem::remove(pathFor(slug), ec) || ec) {
        err = ec ? ec.message() : "the layout file was already gone";
        return false;
    }
    return true;
}

bool Store::saveUndo(const Snapshot& s, std::string& err)
{
    if (!usable()) { err = "no configuration directory"; return false; }
    return writeText(pathFor(kUndoStem), serialize(s), err);
}

bool Store::loadUndo(Snapshot& out) const
{
    if (!usable()) return false;
    std::error_code ec;
    if (!std::filesystem::exists(pathFor(kUndoStem), ec) || ec) return false;
    std::string text, err;
    return readFile(pathFor(kUndoStem), text, err) && parse(text, out, err);
}

// ── UndoSlot ─────────────────────────────────────────────────────────────

std::optional<Snapshot> UndoSlot::swap(Snapshot current)
{
    if (!previous_) return std::nullopt;
    std::optional<Snapshot> next = std::move(previous_);
    previous_ = std::move(current);
    return next;
}

} // namespace pom2::layouts

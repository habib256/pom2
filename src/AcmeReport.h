// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
// An ACME report listing (`acme -r report.txt main.a`) turned into the text
// the debugger already reads: a `.p2map` source map (DebuggerSourceMap). The
// conversion feeds the existing transactional importer, so its bounds and
// refusals still apply. It also keeps the TEXT of every line the report
// lists, for the Source pane to show when the file is not on disk.
//
// ── The format ────────────────────────────────────────────────────────────
// [B] ACME's own report writer, read at two revisions:
//   * git mirror github.com/meonwax/acme @ 99fae48b (ACME 0.96.4, 2019):
//     input.c report_srcchar(), output.c report_binary(), global.h
//     REPORT_BINBUFSIZE 9 / REPORT_ASCBUFSIZE 1024;
//   * SourceForge svn acme-crossass/code-0 trunk r517 (version.h "0.97",
//     6 Nov 2026): input.c report_printline() / report_inputchange() /
//     inputchange_*(), output.c report_binary(), flow.c, macro.c.
// [B] And run: ACME 0.97 "Zem" (28 June 2020, the release) on a test source
//     here; its output is the first fixture of the acme_report test.
//
// A row is   fprintf("%6d  ", line); fprintf("%-4s %-19s", address, bytes);
// then the source line as read, TABs kept, cut at 1023 characters:
//     "     9  0800 a900               START\tlda #$00"
//     "    17  080f 8d00048d01048d02...\t}"
//     "     8                          \t*= $0800"
// so the text starts 32 columns in (wider only when a line number passes
// 999999 or an address passes four hex digits). `address` is the address
// of the row's FIRST byte, lower-case hex; `bytes` the first eight bytes,
// and when there are nine or more the eighth pair is followed by "..." —
// there is no continuation row: a row emitting 30 bytes shows 8 and "...".
// A row that emits nothing has neither field.
//
// The address is the OUTPUT BUFFER's (`out->write_idx`, the `*=` address),
// never the `!pseudopc` one: code assembled to run at $9000 and stored at
// $0827 is listed at $0827.
//
// Rows are written when a line has been READ FROM A FILE and executed, so:
//   * a macro call's bytes land on the call row (0.96 / 0.97 release), and
//     a `!for` / `!do` loop's on the row that closes it (`}`), since the
//     loop runs once its block has been read;
//   * an included file is announced by "\n; ******** Source: NAME" and the
//     return to the parent by the same banner naming the parent again;
//     NAME is the path as ACME opened it (relative to where ACME ran);
//   * 0.96 / 0.97 release print every line, blank ones included, but lose
//     the text of a `!source` line itself (the buffer is cleared on the
//     input change). Trunk r517 drops blank lines, flushes the `!source`
//     line, and reports macro BODIES: "; ******** macro from FILE" before
//     the body rows (numbered in the file the macro was defined in),
//     "; ******** back" on a return into another macro body, and
//     "; ******** done" at the end. Loop bodies are never expanded.
//
// ── Choices the format does not make for us ───────────────────────────────
//  * A row with "..." owns its 9 known bytes, then — at a lower rank — the
//    bytes up to the next row that has an address, unless a `*=` or a
//    `!skip` intervenes, including after a colon on the emitting row.
//    Then the true length is unknown and only the 9 are mapped.
//  * `!pseudopc EXPR {`: blocks are followed by their braces (outside
//    strings and `;` comments, and not inside a reported macro body). The
//    block's offset is EXPR minus the buffer address of its first emitted
//    byte. EXPR is evaluated with numbers, + - * / & | << >> < > ( ), the
//    `NAME = EXPR` assignments the report showed earlier, and the caller's
//    lookup (the debugger passes the loaded label file). The report also
//    lists the lines a false `!if` skipped: for `NAME = EXPR` the lookup's
//    value wins, and without one a name given two values is unknown (`!set`
//    always takes the last line). A block whose
//    EXPR cannot be evaluated keeps its rows OUT of the map (counted in
//    `unresolved`) rather than placing them at the address they were
//    stored at. Not covered: a `!pseudopc` inside a macro body or a
//    loop (its bytes are on the closing row, outside the block), `!skip`
//    before a block's first byte, the deprecated block-less form.
//  * "; ******** back" is ambiguous in trunk: it ends a nested macro OR a
//    loop inside a macro body. The innermost macro is dropped only when
//    another macro is under it; a loop inside a NESTED macro whose two
//    definitions sit in different files is then named after the outer one.
//  * Two rows on one runtime address (overlays assembled to run at the
//    same place): the first keeps it, the other is counted in `skipped`.
//  * Addresses are written for every bank (the unqualified fallback) unless
//    the caller names a POM2 bank, as for cc65.
#ifndef POM2_ACME_REPORT_H
#define POM2_ACME_REPORT_H

#include "DebuggerSourceMap.h"   // kMaxSourceMapBytes
#include "Utf8Path.h"

#include <cstdint>
#include <functional>
#include <iomanip>
#include <locale>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace pom2::acme {

/// A report bigger than this is refused (a whole demo's report is a few MB).
constexpr std::size_t kMaxReportBytes = 16 * 1024 * 1024;
constexpr std::size_t kMaxReportLines = 2'000'000;
/// DebuggerSourceMap's own bounds.
constexpr unsigned long kMaxLineNumber = 1'000'000;
constexpr std::size_t kMaxRanges = 65536;
constexpr std::size_t kMaxNameBytes = 4096;

/// Source text the report carried: file name as listed → line → text.
using SourceText = std::map<std::string, std::map<unsigned, std::string>>;

struct Conversion {
    std::string text;            ///< .p2map text
    std::size_t entries = 0;     ///< ranges written
    std::size_t skipped = 0;     ///< rows with a byte left out (past $FFFF, taken by another row)
    std::size_t unresolved = 0;  ///< rows inside a !pseudopc block whose address was not evaluated
    SourceText sourceText;       ///< every listed line's text, first listing wins
};

/// Resolves a symbol in a `!pseudopc` expression; false when unknown.
using SymbolLookup = std::function<bool(std::string_view name, long long& value)>;

namespace detail {

inline bool isHex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
inline unsigned hexValue(char c)
{
    return c <= '9' ? unsigned(c - '0') : unsigned((c | 0x20) - 'a' + 10);
}
inline bool isDigit(char c) { return c >= '0' && c <= '9'; }
inline bool isNameStart(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.' || c == '@';
}
inline bool isNameChar(char c) { return isNameStart(c) || isDigit(c); }

constexpr std::string_view kBanner = "; ******** ";

/// One listed row.
struct Row {
    unsigned long line = 0;
    bool hasBytes = false;
    unsigned long address = 0;
    unsigned shown = 0;          ///< bytes printed (at most 8)
    bool more = false;           ///< "...": a ninth byte, at least
    std::string_view text;
};

/// "%6d  %-4s %-19s<text>" → Row. False on anything else.
inline bool parseRow(std::string_view s, Row& r)
{
    r = {};
    std::size_t i = 0;
    while (i < s.size() && s[i] == ' ') ++i;
    const std::size_t digits = i;
    while (i < s.size() && isDigit(s[i]) && i - digits < 8) r.line = r.line * 10 + unsigned(s[i++] - '0');
    if (i == digits || (i < s.size() && isDigit(s[i]))) return false;
    // A row whose trailing blanks were trimmed in transit: nothing but the number.
    if (s.find_first_not_of(' ', i) == std::string_view::npos) return true;
    if (s.substr(i, 2) != "  ") return false;
    i += 2;
    std::size_t field = i;
    if (s.substr(i, 4) == "    " || s.size() - i < 4) {
        // No bytes: the address and byte fields are 24 blanks.
        const std::size_t text = field + 24;
        for (std::size_t k = i; k < s.size() && k < text; ++k)
            if (s[k] != ' ') return false;
        r.text = text < s.size() ? s.substr(text) : std::string_view{};
        return true;
    }
    const std::size_t a = i;
    while (i < s.size() && isHex(s[i]) && i - a < 9) r.address = (r.address << 4) | hexValue(s[i++]);
    // "%04x": four digits at least; more than eight is not an address.
    if (i - a < 4 || i - a > 8 || i >= s.size() || s[i] != ' ') return false;
    field = ++i;
    while (i < s.size() && isHex(s[i]) && i - field <= 16) ++i;
    const std::size_t hex = i - field;
    if (hex == 0 || hex % 2 != 0 || hex > 16) return false;
    r.shown = static_cast<unsigned>(hex / 2);
    if (s.substr(i, 3) == "...") {
        if (hex != 16) return false;    // the ellipsis replaces the ninth pair only
        r.more = true;
        i += 3;
    }
    const std::size_t text = field + 19;
    for (std::size_t k = i; k < s.size() && k < text; ++k)
        if (s[k] != ' ') return false;
    r.hasBytes = true;
    r.text = text < s.size() ? s.substr(text) : std::string_view{};
    return true;
}

/// The code part of a source line: up to a `;` that is not in quotes. ACME
/// 0.97 escapes with a backslash inside quotes.
inline std::string_view codePart(std::string_view text)
{
    char quote = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quote) {
            if (c == '\\') ++i;
            else if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == ';') {
            return text.substr(0, i);
        }
    }
    return text;
}

inline std::string_view trim(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

inline bool startsWithNoCase(std::string_view s, std::string_view prefix)
{
    if (s.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i)
        if ((s[i] | 0x20) != (prefix[i] | 0x20)) return false;
    return true;
}

/// True when `code` from `at` on, past its blanks, is `=` and not `==`.
/// Forward only: it runs once per `*` of a line, so a trim (which also eats
/// the blanks at the END of the line) would make a row of `* * * …` followed
/// by a long run of blanks cost the square of its length.
inline bool startsAssignment(std::string_view code, std::size_t at)
{
    while (at < code.size() && (code[at] == ' ' || code[at] == '\t')) ++at;
    return at < code.size() && code[at] == '=' && !(at + 1 < code.size() && code[at + 1] == '=');
}

/// A small evaluator for `!pseudopc` addresses. Anything it does not know —
/// `*`, functions, comparisons, ACME's keyword operators — makes the
/// expression unresolved, never a guess.
class Expression {
public:
    Expression(std::string_view text, const std::function<bool(std::string_view, long long&)>& lookup)
        : s_(text), lookup_(lookup) {}
    bool evaluate(long long& out)
    {
        if (!binary(0, out)) return false;
        space();
        return i_ == s_.size();
    }
private:
    static constexpr long long kLimit = 1LL << 40;
    std::string_view s_;
    std::size_t i_ = 0;
    int depth_ = 0;
    const std::function<bool(std::string_view, long long&)>& lookup_;

    void space() { while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t')) ++i_; }
    bool digits(unsigned base, long long& v)
    {
        const std::size_t start = i_;
        v = 0;
        while (i_ < s_.size()) {
            const char c = s_[i_];
            unsigned d = 0;
            if (base == 2 && (c == '0' || c == '.')) d = 0;
            else if (base == 2 && (c == '1' || c == '#')) d = 1;
            else if (base != 2 && isHex(c) && hexValue(c) < base) d = hexValue(c);
            else break;
            v = v * base + d;
            if (v > kLimit) return false;
            ++i_;
        }
        return i_ > start;
    }
    bool primary(long long& v)
    {
        space();
        if (i_ >= s_.size() || ++depth_ > 64) return false;
        const char c = s_[i_];
        bool ok = false;
        if (c == '(' || c == '[') {
            const char close = c == '(' ? ')' : ']';
            ++i_;
            ok = binary(0, v);
            space();
            ok = ok && i_ < s_.size() && s_[i_] == close;
            ++i_;
        } else if (c == '-' || c == '<' || c == '>' || c == '!') {
            ++i_;
            // [B] ACME docs/QuickRef.txt (the meonwax/acme mirror), operator
            // priorities: "low byte of" / "high byte of" bind weaker than
            // + - * / and the shifts, so `>buf+1` is `>(buf+1)`.
            ok = (c == '<' || c == '>') ? binary(2, v) : primary(v);
            if (!ok) { --depth_; return false; }
            if (c == '-') v = -v;
            else if (c == '<') v &= 0xFF;
            else if (c == '>') v = (v >> 8) & 0xFF;
            else v = ~v;
        } else if (c == '$') {
            ++i_; ok = digits(16, v);
        } else if (c == '%') {
            ++i_; ok = digits(2, v);
        } else if (c == '&') {
            ++i_; ok = digits(8, v);      // octal; ACME 0.97's unary '&' is not followed
        } else if (c == '0' && i_ + 1 < s_.size() && (s_[i_ + 1] | 0x20) == 'x') {
            i_ += 2; ok = digits(16, v);
        } else if (s_.substr(i_, 2) == "0b") {
            i_ += 2; ok = digits(2, v);
        } else if (isDigit(c)) {
            ok = digits(10, v) && (i_ >= s_.size() || !isNameChar(s_[i_]));
        } else if (c == '\'' && i_ + 2 < s_.size() && s_[i_ + 2] == '\'' && s_[i_ + 1] != '\\') {
            v = static_cast<unsigned char>(s_[i_ + 1]);
            i_ += 3; ok = true;
        } else if (isNameStart(c)) {
            const std::size_t start = i_;
            while (i_ < s_.size() && isNameChar(s_[i_])) ++i_;
            const std::string_view name = s_.substr(start, i_ - start);
            std::size_t after = i_;
            while (after < s_.size() && (s_[after] == ' ' || s_[after] == '\t')) ++after;
            ok = (after >= s_.size() || s_[after] != '(') && lookup_ && lookup_(name, v);
        }
        --depth_;
        return ok && v >= -kLimit && v <= kLimit;
    }
    /// Precedence: 1 |, 2 &, 3 << >>, 4 + -, 5 * /.
    bool binary(int minimum, long long& v)
    {
        if (!primary(v)) return false;
        for (;;) {
            space();
            if (i_ >= s_.size()) return true;
            const std::string_view rest = s_.substr(i_);
            int prec = 0; std::size_t width = 1; char op = rest[0];
            if (rest.substr(0, 2) == "<<" || rest.substr(0, 2) == ">>") { prec = 3; width = 2; }
            else if (op == '|') prec = 1;
            else if (op == '&') prec = 2;
            else if (op == '+' || op == '-') prec = 4;
            else if (op == '*' || op == '/') prec = 5;
            else return true;                       // ')' or ']' or an unknown operator
            if (prec <= minimum) return true;
            i_ += width;
            long long rhs = 0;
            if (!binary(prec, rhs)) return false;
            switch (prec) {
            case 1: v |= rhs; break;
            case 2: v &= rhs; break;
            case 3:
                if (rhs < 0 || rhs > 40) return false;
                // Bounded BEFORE the shift: |v| <= 2^40 shifted by 40 would
                // be signed overflow, undefined behaviour.
                if (op == '<' && (v > (kLimit >> rhs) || v < -(kLimit >> rhs))) return false;
                v = op == '<' ? v * (1LL << rhs) : v >> rhs;
                break;
            case 4: v = op == '+' ? v + rhs : v - rhs; break;
            default:
                if (op == '/') { if (rhs == 0) return false; v /= rhs; }
                else {
                    // Bounded before the multiply, as the shift above.
                    const long long m = rhs < 0 ? -rhs : rhs;
                    if (m != 0 && (v > kLimit / m || v < -(kLimit / m))) return false;
                    v *= rhs;
                }
            }
            if (v < -kLimit || v > kLimit) return false;
        }
    }
};

/// A `{ }` block the report opened; `pseudo` for `!pseudopc`.
struct Block {
    bool pseudo = false;
    bool valueKnown = false;
    long long value = 0;
    bool offsetKnown = false;
    long long offset = 0;
};

/// A row with bytes, kept until every row is read.
struct Placed {
    std::size_t file = 0;
    unsigned line = 0;
    unsigned long address = 0;   ///< buffer address of the first byte
    unsigned known = 0;          ///< bytes known to be there
    unsigned long extendTo = 0;  ///< last buffer address it owns at the low rank (0 = none)
    long block = -1;             ///< innermost !pseudopc block, -1 none
};

struct Context { std::size_t file = 0; bool macro = false; };

inline std::string qualified(std::string_view bank, unsigned addr)
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    if (!bank.empty()) out << bank << ':';
    out << '$' << std::uppercase << std::hex << std::setw(4) << std::setfill('0') << addr;
    return out.str();
}

} // namespace detail

/// True when `text` reads as an ACME report: its first non-blank line is
/// the "; ******** Source: " banner ACME writes before the first row.
inline bool looksLikeReport(std::string_view text)
{
    text = debuggerTextWithoutBom(text);
    const auto first = text.find_first_not_of(" \t\r\n");
    return first != std::string_view::npos &&
           text.substr(first, detail::kBanner.size() + 8) == std::string(detail::kBanner) + "Source: ";
}

/// The .p2map text for an ACME report. `bank` is a POM2 bank qualifier
/// ("aux1", "main") or empty for the unqualified fallback; `lookup` names
/// the symbols a `!pseudopc` address may use (the label file).
inline bool toSourceMap(std::string_view report, Conversion& out, std::string& error,
                        std::string_view bank = {}, const SymbolLookup& lookup = {})
{
    using namespace detail;
    out = {}; error.clear();
    if (report.size() > kMaxReportBytes) { error = "The ACME report exceeds 16 MiB."; return false; }

    report = debuggerTextWithoutBom(report);
    std::vector<std::string> files;
    std::map<std::string, std::size_t, std::less<>> fileIndex;
    std::vector<Context> contexts;
    // Where each file sits among `contexts` as a file (not a macro body),
    // -1 when it is not open. A "Source:" naming an open file returns to it,
    // so it is open there at most once. An index, not a walk: macros
    // 4095 deep then half a million "Source:" banners would be two billion steps.
    std::vector<long> fileOpenAt;
    const auto dropContextsFrom = [&](std::size_t keep) {
        for (std::size_t k = keep; k < contexts.size(); ++k)
            if (!contexts[k].macro) fileOpenAt[contexts[k].file] = -1;
        contexts.resize(keep);
    };
    std::vector<Block> blocks;
    std::vector<long> open;                 // indices into blocks, -1 for a plain block
    // The !pseudopc blocks of `open` alone, outermost first: the innermost is the
    // back. Never walk `open` (or settle every entry) per row:
    // 4095 plain braces then two million rows is billions of steps.
    std::vector<long> pseudoOpen;
    std::vector<Placed> placed;
    std::map<std::string, std::optional<long long>, std::less<>> assigned;
    std::size_t number = 0;
    long lastMore = -1;                      // the last placed row with "..."
    bool jumped = false;                     // a `*=` / `!skip` since that row
    // Run-ons are disjoint in a real program; a hostile one could ask for
    // 64 KiB per row, so their total is bounded.
    std::size_t runOnBudget = kMaxReportBytes;

    const std::function<bool(std::string_view, long long&)> resolve =
        [&](std::string_view name, long long& v) {
            const auto it = assigned.find(name);
            if (it != assigned.end()) {
                if (!it->second) return false;
                v = *it->second;
                return true;
            }
            return lookup && lookup(name, v);
        };
    auto fail = [&](const std::string& why) {
        error = why + " at line " + std::to_string(number) + " of the ACME report.";
        return false;
    };

    while (!report.empty()) {
        auto line = debuggerNextLine(report);
        if (++number > kMaxReportLines) return fail("Too many lines");
        const auto first = line.find_first_not_of(" \t");
        if (first == std::string_view::npos) continue;
        if (line.substr(first, kBanner.size()) == kBanner) line.remove_prefix(first);
        if (line.substr(0, kBanner.size()) == kBanner) {
            const std::string_view what = line.substr(kBanner.size());
            const bool source = what.substr(0, 8) == "Source: ";
            const bool macro = what.substr(0, 11) == "macro from ";
            if (source || macro) {
                // ACME prints the path as it opened it: on Windows in the
                // ANSI code page. UTF-8 from here on (utf8OrWindows1252), and
                // the text kept for the Source pane is filed under that name.
                const std::string name = utf8OrWindows1252(what.substr(source ? 8 : 11));
                if (name.empty() || name.size() > kMaxNameBytes || name.find('\0') != std::string::npos) return fail("Bad file name");
                auto known = fileIndex.find(name);
                if (known == fileIndex.end()) {
                    if (files.size() >= 65536) return fail("Too many source files");
                    known = fileIndex.emplace(std::string(name), files.size()).first;
                    files.emplace_back(name);
                    fileOpenAt.push_back(-1);
                }
                const std::size_t id = known->second;
                // "Source:" naming a file already open is a RETURN to it.
                const long openAt = source ? fileOpenAt[id] : -1;
                if (openAt >= 0) dropContextsFrom(static_cast<std::size_t>(openAt) + 1);
                else if (contexts.size() >= 4096) return fail("Inputs nested too deep");
                else {
                    if (!macro) fileOpenAt[id] = static_cast<long>(contexts.size());
                    contexts.push_back({id, macro});
                }
            } else if (what == "back") {
                // Back into a macro body: leave the files it included, then
                // the macro that ended if another one called it.
                bool leftFile = false;
                while (!contexts.empty() && !contexts.back().macro) {
                    dropContextsFrom(contexts.size() - 1);
                    leftFile = true;
                }
                if (!leftFile && contexts.size() >= 2 && contexts[contexts.size() - 2].macro)
                    contexts.pop_back();
                if (contexts.empty()) return fail("\"back\" outside any macro");
            } else if (what == "done") {
                dropContextsFrom(0);
            } else {
                return fail("Unknown banner \"" + std::string(what.substr(0, 40)) + "\"");
            }
            continue;
        }

        Row row;
        if (!parseRow(line, row)) return fail("Malformed row");
        if (row.line > kMaxLineNumber) return fail("Line number out of range");
        if (contexts.empty()) return fail("Row outside any source file");
        const Context ctx = contexts.back();

        bool jumpAfterSeparator = false;
        long active = pseudoOpen.empty() ? -1 : pseudoOpen.back();

        // Braces, assignments and buffer jumps — in the lines read from a
        // file only; a reported macro body is a copy of its definition.
        if (!ctx.macro) {
            const std::string_view code = codePart(row.text);
            std::string_view statement = trim(code);
            const bool isSet = startsWithNoCase(statement, "!set") && statement.size() > 4 &&
                               (statement[4] == ' ' || statement[4] == '\t');
            if (isSet) statement = trim(statement.substr(5));
            if (!statement.empty() && isNameStart(statement[0]) && statement[0] != '.' && statement[0] != '@') {
                std::size_t n = 0;
                while (n < statement.size() && isNameChar(statement[n])) ++n;
                const std::string_view name = statement.substr(0, n);
                // ACME's +2 and +3 select operand width, outside the name.
                if (statement.substr(n, 2) == "+2" || statement.substr(n, 2) == "+3") n += 2;
                const std::string_view rest = trim(statement.substr(n));
                if (startsAssignment(rest, 0) &&
                    (assigned.size() < 65536 || assigned.find(name) != assigned.end())) {
                    long long value = 0;
                    bool known = Expression(rest.substr(1), resolve).evaluate(value);
                    // An unknown !set shadows both the previous value and a
                    // label from the separate symbol file. A plain `=` gives
                    // its symbol the one value it will ever have, so the label
                    // file's is that value; without one, a second, different
                    // value means one of the two lines sat in a false `!if`
                    // (the report lists those lines too) — which, is unknown.
                    if (!isSet) {
                        long long labelled = 0;
                        const auto before = assigned.find(name);
                        if (lookup && lookup(name, labelled)) {
                            value = labelled;
                            known = true;
                        } else if (before != assigned.end() && (!before->second || *before->second != value)) {
                            known = false;
                        }
                    }
                    assigned.insert_or_assign(std::string(name), known ? std::optional{value} : std::nullopt);
                }
            }
            // A leading closing brace changes the PC before this row emits
            // anything. A trailing one in "{ nop }" leaves the nop inside.
            const auto firstStatement = code.find_first_not_of(" \t}:");
            bool separated = false;
            char quote = 0;
            std::size_t pseudoAt = std::string_view::npos;   // where "!pseudopc"'s expression starts
            for (std::size_t k = 0; k < code.size(); ++k) {
                const char c = code[k];
                if (quote) {
                    if (c == '\\') ++k;
                    else if (c == quote) quote = 0;
                    continue;
                }
                const bool statementStart = k == 0 || code[k - 1] == ' ' || code[k - 1] == '\t' || code[k - 1] == ':' ||
                                            code[k - 1] == '{';
                if (c == '"' || c == '\'') quote = c;
                else if (c == ':') separated = true;
                else if (c == '!' && statementStart && startsWithNoCase(code.substr(k), "!pseudopc") &&
                         (k + 9 >= code.size() || !isNameChar(code[k + 9]))) {
                    pseudoAt = k + 9;
                    k += 8;
                } else if (statementStart &&
                           ((c == '!' && startsWithNoCase(code.substr(k), "!skip") &&
                             (k + 5 >= code.size() || !isNameChar(code[k + 5]))) ||
                            (c == '*' && startsAssignment(code, k + 1)))) {
                    jumped = true;
                    // In "!fill 9,0 : !skip 7" the gap follows the bytes.
                    // A leading "*= ... : !fill" only moves their origin.
                    jumpAfterSeparator = separated;
                } else if (c == '{') {
                    if (open.size() >= 4096) return fail("Blocks nested too deep");
                    if (pseudoAt != std::string_view::npos) {
                        Block b; b.pseudo = true;
                        b.valueKnown = Expression(code.substr(pseudoAt, k - pseudoAt), resolve).evaluate(b.value);
                        if (blocks.size() >= 65536) return fail("Too many !pseudopc blocks");
                        blocks.push_back(b);
                        active = static_cast<long>(blocks.size() - 1);
                        open.push_back(active);
                        pseudoOpen.push_back(active);
                        pseudoAt = std::string_view::npos;
                    } else {
                        open.push_back(-1);
                    }
                } else if (c == '}') {
                    if (!open.empty()) {
                        if (open.back() >= 0) pseudoOpen.pop_back();
                        open.pop_back();
                        if (k < firstStatement && firstStatement != std::string_view::npos)
                            active = pseudoOpen.empty() ? -1 : pseudoOpen.back();
                    }
                }
            }
        }

        // Keep the line's text for a source file that is not on disk.
        if (row.line > 0 && row.text.size() <= 1024)
            out.sourceText[files[ctx.file]].emplace(static_cast<unsigned>(row.line), std::string(row.text));

        if (!row.hasBytes) continue;
        // The first byte of a !pseudopc block fixes its offset (and that of
        // any enclosing block that had none yet: they start here too).
        auto settle = [&](long b) {
            if (b < 0) return;
            Block& block = blocks[static_cast<std::size_t>(b)];
            if (!block.offsetKnown) {
                block.offsetKnown = true;
                block.offset = block.value - static_cast<long long>(row.address);
            }
        };
        // A block is settled together with every block open around it, so
        // the settled ones are the outermost: from the innermost out, the
        // first one already settled ends the walk (each is settled once).
        for (auto k = pseudoOpen.size(); k-- > 0;) {
            if (blocks[static_cast<std::size_t>(pseudoOpen[k])].offsetKnown) break;
            settle(pseudoOpen[k]);
        }
        settle(active);
        // A previous "..." row runs on to here, unless the buffer jumped.
        if (lastMore >= 0) {
            Placed& p = placed[static_cast<std::size_t>(lastMore)];
            const unsigned long start = p.address + p.known;
            if (!jumped && row.address > start && row.address - start <= runOnBudget &&
                row.address - p.address <= 0x10000) {
                p.extendTo = row.address - 1;
                runOnBudget -= row.address - start;
            }
            lastMore = -1;
        }
        jumped = jumpAfterSeparator;
        if (row.line == 0) { ++out.skipped; continue; }
        Placed p;
        p.file = ctx.file;
        p.line = static_cast<unsigned>(row.line);
        p.address = row.address;
        p.known = row.shown + (row.more ? 1 : 0);
        p.block = active;
        if (row.more) lastMore = static_cast<long>(placed.size());
        placed.push_back(p);
    }

    // Per runtime byte: the owning row and its rank (2 listed, 1 run-on).
    std::vector<long> owner(0x10000, -1);
    std::vector<uint8_t> rank(0x10000, 0);
    for (std::size_t k = 0; k < placed.size(); ++k) {
        const Placed& p = placed[k];
        long long offset = 0;
        if (p.block >= 0) {
            const Block& b = blocks[static_cast<std::size_t>(p.block)];
            if (!b.valueKnown || !b.offsetKnown) { ++out.unresolved; continue; }
            offset = b.offset;
        }
        bool lost = false;
        // 64-bit: where `unsigned long` is 32 bits (MSVC, wasm32) a row at
        // $FFFFFFFF would make `a <= last` always true: an endless loop.
        const uint64_t first = p.address;
        const uint64_t last = p.extendTo > p.address ? uint64_t{p.extendTo} : first + p.known - 1;
        for (uint64_t a = first; a <= last; ++a) {
            const uint8_t mine = a < first + p.known ? 2 : 1;
            const long long runtime = static_cast<long long>(a) + offset;
            if (runtime < 0 || runtime > 0xFFFF) { if (mine == 2) lost = true; continue; }
            const auto r = static_cast<std::size_t>(runtime);
            if (rank[r] < mine) { rank[r] = mine; owner[r] = static_cast<long>(k); }
            else if (mine == 2 && owner[r] != static_cast<long>(k)) lost = true;
        }
        if (lost) ++out.skipped;
    }

    std::ostringstream map;
    map.imbue(std::locale::classic());
    map << "# Converted by POM2 from an ACME report.\n";
    unsigned a = 0;
    while (a < 0x10000) {
        if (owner[a] < 0) { ++a; continue; }
        const Placed& p = placed[static_cast<std::size_t>(owner[a])];
        unsigned b = a;
        while (b + 1 < 0x10000 && owner[b + 1] >= 0) {
            const Placed& n = placed[static_cast<std::size_t>(owner[b + 1])];
            if (n.file != p.file || n.line != p.line) break;
            ++b;
        }
        if (out.entries >= kMaxRanges) {
            error = "The ACME report maps more than 65536 ranges.";
            return false;
        }
        map << qualified(bank, a) << '-' << qualified({}, b) << ' '
            << std::quoted(files[p.file]) << ' ' << p.line << '\n';
        ++out.entries;
        if (map.tellp() > static_cast<std::streamoff>(kMaxSourceMapBytes)) {
            error = "The converted source map exceeds 4 MiB.";
            return false;
        }
        a = b + 1;
    }
    if (out.entries == 0) {
        error = out.unresolved
            ? "The ACME report's code is all inside !pseudopc blocks POM2 could not place "
              "(load the label file in Symbols first)."
            : "The ACME report has no code lines.";
        return false;
    }
    out.text = map.str();
    return true;
}

} // namespace pom2::acme

#endif

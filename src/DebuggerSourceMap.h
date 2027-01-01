// POM2 bank-qualified source ranges. Import is bounded and transactional.
#ifndef POM2_DEBUGGER_SOURCE_MAP_H
#define POM2_DEBUGGER_SOURCE_MAP_H
#include "DebuggerSymbols.h"
#include "Utf8Path.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <iterator>
#include <iomanip>
#include <sstream>
#include <vector>
namespace pom2 {
/// The largest .p2map text the importer takes. The cc65 and ACME converters
/// stop at it too: a 5 MB input can expand to 263 MB.
inline constexpr std::size_t kMaxSourceMapBytes = 4u * 1024 * 1024;
class DebuggerSourceMap {
public:
    struct Entry { DebugAddress start; uint16_t end; std::string file; unsigned line; };
    bool load(const std::string& text, std::string& error) {
        error.clear();
        if (text.size()>kMaxSourceMapBytes) { error="Source map exceeds 4 MiB."; return false; }
        std::vector<Entry> entries;
        std::map<DebugBank,uint16_t> ends;
        auto input = debuggerTextWithoutBom(text);
        unsigned number=0;
        DebuggerSymbols parser;
        while (!input.empty()) {
            ++number;
            std::istringstream words{std::string(debuggerNextLine(input))};
            words >> std::ws;
            if (words.eof() || words.peek()=='#') continue;
            Entry entry{}; std::string range, extra, sourceLine; uint16_t end=0;
            words >> range >> std::quoted(entry.file);
            const bool separator = std::isspace(words.peek());
            words >> sourceLine;
            std::string_view digits(sourceLine);
            if (digits.substr(0, 1) == "+") digits.remove_prefix(1);
            const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), entry.line, 10);
            const bool validLine = parsed.ec == std::errc{} && parsed.ptr == digits.data() + digits.size() &&
                                   entry.line > 0 && entry.line <= 1000000;
            // A name is the text of another program (an assembler wrote it
            // as its C runtime got it): UTF-8 from here on, so it reaches the
            // file system through Utf8Path.h like any other (utf8OrWindows1252).
            entry.file = utf8OrWindows1252(entry.file);
            const auto dash=range.find('-');
            const bool valid = words && separator && !(words >> extra) && validLine &&
                !entry.file.empty() && entry.file.size()<=4096 && entry.file.find('\0')==std::string::npos &&
                parser.resolveLocation(range.substr(0,dash),entry.start) &&
                (dash==std::string::npos || DebuggerSymbols::address(range.substr(dash+1),end));
            entry.end = dash==std::string::npos ? entry.start.addr : end;
            std::vector<Entry> cells;
            if (valid && entry.end>=entry.start.addr) appendCells(entry,cells);
            if (cells.empty() || entries.size()+cells.size()>65536) {
                error="Invalid source range at line "+std::to_string(number); return false;
            }
            for (auto& cell:cells) {
                if (!namesCell(cell.start) || !namesCell({cell.end,cell.start.bank})) {
                    error="Unreachable source range at line "+std::to_string(number);
                    return false;
                }
                entries.push_back(std::move(cell));
            }
        }
        if (entries.empty()) { error="No source ranges found."; return false; }
        // Sort independently per bank, reject ambiguous overlapping ranges:
        // two rows that spell the same cells two ways are one such overlap.
        std::sort(entries.begin(),entries.end(),[](const Entry& a,const Entry& b) {
            return a.start.bank==b.start.bank ? a.start.addr<b.start.addr : a.start.bank<b.start.bank;
        });
        for (const auto& entry:entries) {
            auto previous=ends.find(entry.start.bank);
            if (previous!=ends.end() && previous->second>=entry.start.addr) {
                error="Overlapping source ranges."; return false;
            }
            ends[entry.start.bank]=entry.end;
        }
        entries_=std::move(entries); return true;
    }
    /// The row of the cell an access names (physicalCell, as the ranges are
    /// kept), else an unqualified row at its address.
    const Entry* lookup(DebugAddress address) const {
        if (const auto* exact=find(physicalCell(address))) return exact;
        address.bank={}; return find(address);
    }
    /// Ranges kept: a row spelt `aux0a15:` that crosses a seam of the flip
    /// counts once per piece.
    std::size_t size() const { return entries_.size(); }
private:
    /// A row as the cells it names. Every bank but AuxA15 already is one. An
    /// A15-inverted row is cut where the cells it reaches stop following each
    /// other (DebugAddress.h: $4000, $5000, $6000, $8000, $C000, $D000,
    /// $E000), and each piece is kept under the physical range it reaches, so
    /// a line fetched flipped and the same cell reached plainly find the same
    /// row. A piece no access reaches ($C000-$CFFF, $D000-$DFFF without its
    /// bank) keeps its spelling for load() to reject.
    static void appendCells(const Entry& row,std::vector<Entry>& out) {
        // A language card bank named at $E000-$FFFF is the card's shared
        // 8 KB (physicalCell): a row spelt `lc2:$DFF0-$E00F` is cut at
        // $E000 and its upper piece kept under lc0, or no lookup finds it.
        const auto kind=row.start.bank.kind;
        if ((kind==DebugBank::Language || kind==DebugBank::AuxLanguage) && row.end>=0xE000) {
            if (row.start.addr<0xE000) {
                Entry low=row;
                low.end=0xDFFF;
                out.push_back(std::move(low));
            }
            Entry high=row;
            high.start=physicalCell({std::max<uint16_t>(row.start.addr,0xE000),row.start.bank});
            out.push_back(std::move(high));
            return;
        }
        if (kind!=DebugBank::AuxA15) { out.push_back(row); return; }
        static constexpr uint32_t kSeams[]={0x4000,0x5000,0x6000,0x8000,0xC000,0xD000,0xE000,0x10000};
        uint32_t from=row.start.addr;
        for (const uint32_t seam:kSeams) {
            if (seam<=from) continue;
            const uint32_t to=std::min<uint32_t>(row.end,seam-1);
            Entry piece=row;
            piece.start=physicalCell({static_cast<uint16_t>(from),row.start.bank});
            piece.end=static_cast<uint16_t>(piece.start.addr+(to-from));
            out.push_back(std::move(piece));
            if (to==row.end) return;
            from=seam;
        }
    }
    const Entry* find(DebugAddress address) const {
        const auto after=std::upper_bound(entries_.begin(),entries_.end(),address,
            [](const DebugAddress& a,const Entry& b) {
                return a.bank==b.start.bank ? a.addr<b.start.addr : a.bank<b.start.bank;
            });
        if (after==entries_.begin()) return nullptr;
        const auto& entry=*std::prev(after);
        return entry.start.bank==address.bank && address.addr<=entry.end ? &entry : nullptr;
    }
    std::vector<Entry> entries_;
};
}
#endif

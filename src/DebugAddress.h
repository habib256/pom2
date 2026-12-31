// POM2 debugger physical address identity. No bus accesses or emulator dependencies.
#ifndef POM2_DEBUG_ADDRESS_H
#define POM2_DEBUG_ADDRESS_H
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <charconv>
#include <string_view>
#include <system_error>
#include <string>
#include <tuple>
namespace pom2 {
struct DebugBank {
    // AuxA15 is not a physical bank: it is how a 6502 aux access reads while
    // the card in the //e aux slot (the Premium SoftCard //e) inverts A15, a
    // CPU address that lands on another cell of the aux RAM. `segment` is the
    // language card bank (1 or 2) at $D000-$DFFF, 0 elsewhere. It names the
    // access, never a stored breakpoint: physicalCell() turns it into the
    // cell it reaches. Last, so every kind before it keeps its number.
    // Mixed is no bank either: what a Memory Viewer shows when several are
    // ticked (memview::switchesOf reads `index` and `segment`). It never
    // leaves the viewers: parse() refuses it, sourceBankAt() names the cell.
    enum Kind : uint8_t { Any, Main, Aux, Language, AuxLanguage, Rom, Slot, Io, Flat, Ignored, AuxA15, Mixed };
    Kind kind = Any;
    uint8_t index = 0, segment = 0;
    bool operator<(const DebugBank& b) const {
        return std::tie(kind,index,segment) < std::tie(b.kind,b.index,b.segment);
    }
    bool operator==(const DebugBank& b) const { return kind==b.kind && index==b.index && segment==b.segment; }
    bool operator!=(const DebugBank& b) const { return !(*this==b); }
    std::string text() const {
        switch (kind) {
        case Any: return "*"; case Main: return "main"; case Flat: return "flat";
        case Io: return "io"; case Ignored: return "ignored";
        case Aux: return "aux" + std::to_string(index);
        case Language: return "lc" + std::to_string(segment);
        case AuxLanguage: return "aux" + std::to_string(index) + "lc" + std::to_string(segment);
        case AuxA15: return "aux" + std::to_string(index) + "a15" +
                            (segment ? "lc" + std::to_string(segment) : std::string());
        case Rom: return "rom" + std::to_string(index);
        case Slot: return "slot" + std::to_string(index);
        case Mixed: return "mixed";
        }
        return "?";
    }
    static bool parse(std::string_view text, DebugBank& out) {
        DebugBank bank;
        if (text == "*") bank.kind = Any;
        else if (text == "main") bank.kind = Main;
        else if (text == "flat") bank.kind = Flat;
        else if (text == "io") bank.kind = Io;
        else if (text == "ignored") bank.kind = Ignored;
        else if (text.substr(0,3) == "aux") {
            text.remove_prefix(3);
            unsigned index = 0;
            const auto number = std::from_chars(text.data(),text.data()+text.size(),index,10);
            if (number.ec != std::errc{} || index > 127 ||
                (text.size() > 1 && text.front() == '0' && number.ptr > text.data()+1)) return false;
            bank.index = static_cast<uint8_t>(index);
            text.remove_prefix(static_cast<std::size_t>(number.ptr-text.data()));
            if (text.empty()) bank.kind = Aux;
            else if (text.substr(0,3) == "a15") {
                text.remove_prefix(3);
                bank.kind = AuxA15;
                if (!text.empty()) {
                    if (text != "lc1" && text != "lc2") return false;
                    bank.segment = static_cast<uint8_t>(text[2]-'0');
                }
            } else {
                if (text.size() != 3 || text.substr(0,2) != "lc" || text[2] < '0' || text[2] > '2') return false;
                bank.kind = AuxLanguage;
                bank.segment = static_cast<uint8_t>(text[2]-'0');
            }
        } else if (text.size() == 3 && text.substr(0,2) == "lc" && text[2] >= '0' && text[2] <= '2') {
            bank.kind = Language; bank.segment = static_cast<uint8_t>(text[2]-'0');
        } else if (text.size() == 4 && text.substr(0,3) == "rom" && text[3] >= '0' && text[3] <= '1') {
            bank.kind = Rom; bank.index = static_cast<uint8_t>(text[3]-'0');
        } else if (text.size() == 5 && text.substr(0,4) == "slot" && text[4] >= '1' && text[4] <= '7') {
            bank.kind = Slot; bank.index = static_cast<uint8_t>(text[4]-'0');
        } else return false;
        out = bank;
        return true;
    }
};
struct DebugAddress {
    uint16_t addr = 0;
    DebugBank bank{};
    bool operator<(const DebugAddress& b) const {
        return addr != b.addr ? addr < b.addr : bank < b.bank;
    }
    bool operator==(const DebugAddress& b) const { return addr==b.addr && bank==b.bank; }
    bool operator!=(const DebugAddress& b) const { return !(*this==b); }
    std::string text() const {
        char hex[8]; std::snprintf(hex,sizeof(hex),":$%04X",addr);
        return bank.text()+hex;
    }
};

// The Premium SoftCard //e's A15 flip, read off the 6502 BIOS that uses it
// ([C] Microsoft SoftCard //e CP/M 2.25, 6502 BIOS $D6A5, $D913, $D37C;
// PremiumSoftCard.h): the card's 64 KB is laid out by physical address,
// $0000-$BFFF the aux bank, $C000-$CFFF the aux language card's $D000 bank 1,
// $D000-$DFFF its bank 2, $E000-$FFFF its $E000-$FFFF, and a flipped access
// reaches the physical cell at its own physical address ^ $8000 (Memory.cpp
// iieMemRead / iieMemWrite, MemoryLanguageCard.cpp flippedLcCell).

/// The physical cell a debug address names. Every bank but AuxA15 already
/// is one and comes back as given; an AuxA15 access comes back as the aux
/// RAM or aux language card cell it reaches — `aux0a15:$0123` is
/// `aux0:$8123`, `aux0a15lc2:$D123` is `aux0:$5123`. An AuxA15 address no
/// access can have ($C000-$CFFF, or $D000-$DFFF without its bank) comes back
/// as given and so matches nothing. A language card bank named at
/// $E000-$FFFF (`lc2:$E000`, `aux0lc1:$F000`) comes back as the card's one
/// shared 8 KB there, segment 0 — the cell every access reaches whichever
/// $D000 bank is selected (Memory::debugBank). Kept as spelt, such a
/// breakpoint or watch never stopped (bug hunt 2026-12-16), while
/// writePhysicalRam wrote the shared cell.
inline DebugAddress physicalCell(DebugAddress at)
{
    if ((at.bank.kind == DebugBank::Language || at.bank.kind == DebugBank::AuxLanguage) &&
        at.addr >= 0xE000) {
        at.bank.segment = 0;
        return at;
    }
    if (at.bank.kind != DebugBank::AuxA15) return at;
    const uint8_t i = at.bank.index;
    if (at.addr < 0xC000) {
        const auto p = static_cast<uint16_t>(at.addr ^ 0x8000);
        if (p < 0xC000) return {p, {DebugBank::Aux, i}};
        if (p >= 0xE000) return {p, {DebugBank::AuxLanguage, i, 0}};
        if (p >= 0xD000) return {p, {DebugBank::AuxLanguage, i, 2}};
        return {static_cast<uint16_t>(p + 0x1000), {DebugBank::AuxLanguage, i, 1}};
    }
    if (at.addr >= 0xE000) return {static_cast<uint16_t>(at.addr ^ 0x8000), {DebugBank::Aux, i}};
    if (at.addr >= 0xD000 && (at.bank.segment == 1 || at.bank.segment == 2)) {
        const auto p = static_cast<uint16_t>(at.bank.segment == 2 ? at.addr : at.addr - 0x1000);
        return {static_cast<uint16_t>(p ^ 0x8000), {DebugBank::Aux, i}};
    }
    return at;
}

/// True when `at` names a cell an access can reach, as Memory::debugBank
/// reports accesses: main and aux RAM below $C000 only, a language card at
/// $E000-$FFFF or at $D000-$DFFF with its bank (lc1 / lc2), and an AuxA15
/// address unless physicalCell() hands it back unchanged. A breakpoint, a
/// watchpoint or a session key that names no cell could never stop
/// (`main:E000`, `lc1:0800`, `lc0:D000` were stored and listed until the
/// bug hunt of 2026-12-19), and kind AuxA15 is not one a stored key may
/// have (SessionDebugger.cpp), so the Debugger refuses it. ROM, slot and
/// I/O kinds are not narrowed: several addresses carry them.
inline bool namesCell(DebugAddress at)
{
    const DebugAddress c = physicalCell(at);
    switch (c.bank.kind) {
    case DebugBank::Mixed:
    case DebugBank::AuxA15: return false;
    case DebugBank::Main:
    case DebugBank::Aux:    return c.addr < 0xC000;
    case DebugBank::Language:
    case DebugBank::AuxLanguage:
        return c.addr >= 0xE000 ||
               (c.addr >= 0xD000 && (c.bank.segment == 1 || c.bank.segment == 2));
    default: return true;
    }
}

/// Why namesCell() refused `at`, as one sentence for the user: the
/// Breakpoints field's status and the Watch row's disabled BPMR/BPMW
/// tooltip say the same thing. The A15 sentence only for an AuxA15
/// spelling: `main:E000`, `lc1:0800`, `lc0:D000` are refused for another
/// reason (the bank has no cell there).
inline std::string noCellReason(const DebugAddress& at)
{
    return at.bank.kind == DebugBank::AuxA15
        ? at.text() + " names no cell: an A15-inverted access never "
          "reaches it (at $D000-$DFFF write aux0a15lc1 or aux0a15lc2)."
        : at.text() + " names no cell: main and aux RAM end at $BFFF, a "
          "language card is $D000-$DFFF with its bank (lc1, lc2) or $E000-$FFFF.";
}

/// The other way: the CPU address at which a flipped aux access reaches the
/// physical cell `cell` (an Aux or AuxLanguage one), so a watchpoint there
/// can divert that address too. False for any other cell.
inline bool a15Alias(DebugAddress cell, uint16_t& cpu)
{
    if (cell.bank.kind == DebugBank::Aux && cell.addr < 0xC000) {
        const auto q = static_cast<uint16_t>(cell.addr ^ 0x8000);
        cpu = q >= 0xC000 && q < 0xD000 ? static_cast<uint16_t>(q + 0x1000) : q;   // bank 1
        return true;
    }
    if (cell.bank.kind == DebugBank::AuxLanguage && cell.addr >= 0xD000 &&
        (cell.addr >= 0xE000) == (cell.bank.segment == 0)) {
        const auto p = static_cast<uint16_t>(cell.bank.segment == 1 ? cell.addr - 0x1000 : cell.addr);
        cpu = static_cast<uint16_t>(p ^ 0x8000);
        return true;
    }
    return false;
}

/// Where the CPU reaches what `at` names now: the address to list and the
/// bank the CPU view gives that line. `banks` holds the CPU view's bank of
/// each of the 65536 addresses (Memory::debugBank). An unqualified address
/// takes the bank mapped there. A cell reached at the address as spelt stays
/// there; otherwise it goes to the address that reaches it now — its own
/// (`aux0a15:$0123` read plainly at `$8123`) or its flipped alias
/// (`aux0:$8123` fetched at `$0123`, a15Alias) — since the address as spelt
/// then shows another cell. One mapped nowhere now keeps its own address and
/// key, so a Run To Cursor waits for it.
inline DebugAddress cpuSpot(DebugAddress at, const DebugBank* banks)
{
    if (at.bank.kind == DebugBank::Any) return {at.addr, banks[at.addr]};
    const DebugAddress cell = physicalCell(at);
    const auto reaches = [&](uint16_t cpu) { return physicalCell({cpu, banks[cpu]}) == cell; };
    if (reaches(at.addr)) return at;
    if (reaches(cell.addr)) return {cell.addr, banks[cell.addr]};
    uint16_t alias = 0;
    if (a15Alias(cell, alias) && reaches(alias)) return {alias, banks[alias]};
    return at;
}
}
#endif

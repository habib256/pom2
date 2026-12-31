// SPDX-License-Identifier: GPL-3.0-or-later
#include "Pom2MemoryViewer.h"
#include "Memory.h"
#include "SlotBus.h"
#include "SlotPeripheral.h"
#include <algorithm>
namespace mv = pom2::memview;
using pom2::DebugBank;

void captureMemoryViewerFrame(const Memory& mem, const std::vector<DebugBank>& sources,
                              bool wantBanks, MemoryViewerFrame& out)
{
    out.cpu.resize(0x10000);
    mem.snapshotCpuView(out.cpu.data());
    for (int page = 0; page < 256; ++page)
        out.pageBanks[static_cast<std::size_t>(page)] = mem.debugBank(static_cast<uint16_t>(page << 8));
    if (wantBanks) {
        // Every address, as the Debugger's own snapshot asks it.
        out.banks.resize(0x10000);
        for (uint32_t a = 0; a < 0x10000; ++a) out.banks[a] = mem.debugBank(static_cast<uint16_t>(a));
    } else {
        out.banks.clear();
    }
    out.iie      = mem.isIIE();
    out.iicClass = mem.isIIcClass();
    out.altChar  = mem.getDisplayState().altChar;
    out.auxBanks = std::max<uint32_t>(1, mem.ramWorksBanks());
    for (int slot = 1; slot <= 7; ++slot) {
        const SlotPeripheral* card = mem.slotBus().peripheral(slot);
        out.slotHasCard[static_cast<std::size_t>(slot)] = card != nullptr;
        const std::string_view name = card ? card->name() : std::string_view{};
        out.slotKind[slot] = (name == "Mockingboard" || name == "Phasor") ? 1
                           : name == "Disk II" ? 2 : 0;
    }

    out.physical.clear();
    for (const DebugBank& s : sources) {
        if (s.kind == DebugBank::Any || !mv::validSource(s)) continue;
        if (std::any_of(out.physical.begin(), out.physical.end(),
                        [&](const MemoryViewerFrame::Physical& p) { return p.source == s; }))
            continue;
        MemoryViewerFrame::Physical p;
        p.source = s;
        p.bytes.assign(0x10000, 0);
        p.known.assign(0x10000, 0);
        const bool auxOk = out.iie && s.index < out.auxBanks;
        const SlotPeripheral* card = s.kind == DebugBank::Slot ? mem.slotBus().peripheral(s.index) : nullptr;
        for (uint32_t a = 0; a < 0x10000; ++a) {
            const auto addr = static_cast<uint16_t>(a);
            if (!mv::sourceCovers(s, addr)) continue;
            uint8_t v = 0;
            bool ok = true;
            // Every read below is a plain load (Memory.h: the heatmap's
            // peeks): no soft switch, no card register, no latch.
            const DebugBank part = mv::sourcePart(s, addr);
            switch (part.kind) {
                case DebugBank::Main:
                    v = mem.lcPhysicalPeek(addr);                        // < $C000: main RAM
                    break;
                case DebugBank::Aux:
                    ok = auxOk;
                    // What aux:addr names — a plain aux access, the screen's
                    // bytes — not a Premium SoftCard's DRAM under the text page.
                    if (ok) v = mem.auxPhysicalPeek(s.index, addr, /*cardCells=*/false);
                    break;
                case DebugBank::Language:
                    v = mem.lcPhysicalPeek(mv::languageCardCell(part, addr));
                    break;
                case DebugBank::AuxLanguage:
                    ok = auxOk;
                    if (ok) v = mem.auxPhysicalPeek(s.index, mv::languageCardCell(part, addr));
                    break;
                case DebugBank::Rom:
                    if (addr >= 0xD000) v = mem.romPeek(addr);
                    else if (out.iie)   v = mem.internalIORomData()[addr - 0xC000];
                    else                ok = false;                      // a ][ has no internal ROM there
                    break;
                case DebugBank::Slot:
                    // Only what the card can say without an action (several
                    // decode MMIO in their own page): else "unknown".
                    ok = card && (addr < 0xC800
                        ? card->peekSlotRom(static_cast<uint8_t>(addr & 0xFF), v)
                        : card->peekExpansionRom(static_cast<uint16_t>(addr - 0xC800), v));
                    break;
                default:
                    ok = false;
                    break;
            }
            p.bytes[a] = v;
            p.known[a] = ok ? 1 : 0;
        }
        out.physical.push_back(std::move(p));
    }
    out.valid = true;
}

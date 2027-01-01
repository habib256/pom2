// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "debugger/DebuggerMemoryRow.h"
#include "memoryviewer/MemoryViewerPolicy.h"

inline int grouikBanks()
{
    using namespace pom2;
    using B = DebugBank;
    EmulationController ctrl;
    int count = 0, failed = 0;
    const auto report = [&](bool ok, const std::string& title) {
        std::printf("%03d %s %s\n", ++count, ok ? "PASS" : "FAIL", title.c_str());
        failed += !ok;
    };
    {
        auto state = ctrl.lockState();
        state.memory().setIIEMode(true);
        state.memory().setRamWorksBanks(4);
        state.memory().memWrite(0xc073, 3);
    }

    // Exercise every combination independently of the mapping implementation.
    // In particular, the value saved for undo must come from the write side.
    for (unsigned flags = 0; flags < 64; ++flags) {
        const bool rd = flags & 1, wr = flags & 2, zp = flags & 4;
        const bool store = flags & 8, page = flags & 16, hires = flags & 32;
        MemoryRow row;
        {
            auto state = ctrl.lockState();
            auto& m = state.memory();
            m.memWrite(0xc002 + rd, 0);
            m.memWrite(0xc004 + wr, 0);
            m.memWrite(0xc008 + zp, 0);
            m.memWrite(0xc000 + store, 0);
            m.memRead(0xc054 + page);
            m.memRead(0xc056 + hires);
            row = readMemoryRow(m);
        }
        const auto bank = [](bool aux) { return aux ? B{B::Aux, 3} : B{B::Main}; };
        bool ok = true;
        for (uint16_t a : {0x0000, 0x01ff, 0x0200, 0x03ff, 0x0400, 0x07ff,
                           0x0800, 0x1fff, 0x2001, 0x3fff, 0x4000, 0xbfff}) {
            const bool text = a >= 0x400 && a < 0x800;
            const bool hgr = a >= 0x2000 && a < 0x4000;
            const bool overridePage = store && (text || (hgr && hires));
            const bool readAux = a < 0x200 ? zp : overridePage ? page : rd;
            const bool writeAux = a < 0x200 ? zp : overridePage ? page : wr;
            const auto& region = a < 0x200 ? row.zeroPage : text ? row.text : hgr ? row.hires : row.ram;
            ok &= region.read == bank(readAux) && region.write == bank(writeAux);
            {
                auto state = ctrl.lockState();
                auto& m = state.memory();
                m.mainRamData()[a] = 0x23;
                m.auxDataMutable()[a] = 0x56;
                ok &= m.peekCpuView(a) == (readAux ? 0x56 : 0x23);
            }
            B target{};
            const int old = debugger::writeViewerByte(ctrl, a, 0x91, target);
            ok &= old == (writeAux ? 0x56 : 0x23) && target == bank(writeAux);
            {
                auto state = ctrl.lockState();
                auto& m = state.memory();
                ok &= m.mainRamData()[a] == (writeAux ? 0x23 : 0x91);
                ok &= m.auxDataMutable()[a] == (writeAux ? 0x91 : 0x56);
            }
            ok &= old >= 0 && debugger::writeViewerByte(ctrl, a, uint8_t(old), target) == 0x91;
        }
        report(ok, "RD WR ZP STORE PAGE HIRES " + std::to_string(rd) + std::to_string(wr) +
               std::to_string(zp) + std::to_string(store) + std::to_string(page) + std::to_string(hires));
    }

    for (bool rd : {false, true})
    for (uint16_t a : {0x0000, 0x01ff, 0x0200, 0x0400, 0x07ff, 0x0800, 0x2000, 0x3fff, 0x4000, 0xbfff}) {
        {
            auto state = ctrl.lockState();
            auto& m = state.memory();
            m.memWrite(0xc000, 0);
            m.memWrite(0xc009, 0);
            m.memWrite(0xc002 + rd, 0);
            m.memWrite(0xc005, 0);
            m.memWrite(0xc073, 0x7f);
            if (!m.ramWorksBankAbsent() || m.debugBank(a, true).kind != B::Ignored) return 1;
        }
        B target{};
        const int old = debugger::writeViewerByte(ctrl, a, 0x37, target);
        report(old < 0 && target.kind == B::Any, "absent " + DebugAddress{a, {B::Aux, 127}}.text() +
               (rd ? " RAMRD on" : " RAMRD off"));
    }

    // LC0 denotes only the common high area. It cannot pick a $D000 bank.
    for (B shared : {B{B::Language}, B{B::AuxLanguage}, B{B::AuxLanguage, 3}, B{B::AuxLanguage, 127}})
    for (uint16_t a : {0xd000, 0xdfff, 0xe000, 0xffff}) {
        const B current{B::Language, 0, 2};
        const B expected = a < 0xe000 ? B{} : B{shared.kind, shared.index, 2};
        report(memview::sourceFor({a, shared}, current) == expected,
               "show " + DebugAddress{a, shared}.text());
    }
    return failed || count != 100;
}

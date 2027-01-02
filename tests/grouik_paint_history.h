// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdio>
#include <array>

inline int hgrpaint::HgrPaintEditorTestAccess::historyCases()
{
    int id = 0, failures = 0;
    for (int mode : {2, 3, 0, 1})
    for (bool page : {false, true})
    for (bool forward : {false, true})
    for (int scenario = (mode >= 2 ? 0 : 4); scenario <= 4; ++scenario) {
        E e(nullptr);
        e.switchPage(mode, page);
        const int main = mode == 2 ? 8192 : mode == 3 ? 1024 : 0;
        const auto edit = [&](int off, uint8_t value) {
            const auto old = e.shadow[off];
            e.shadow[off] = value;
            e.emitShadowEdit(off, old);
        };
        e.shadow[0] = 0x11;
        if (main) e.shadow[main] = 0x22;
        const auto before = e.shadow;
        e.beginStroke();
        if (scenario == 3) { edit(0, 1); edit(main, 2); }
        edit(0, 0xaa);
        if (main && scenario != 0) edit(main, 0xbb);
        edit(main + 1, 0xcc);
        e.commitStroke();
        const auto after = e.shadow;
        if (forward) e.doUndo();
        auto expected = forward ? after : before;
        const auto replay = [&] { if (forward) e.doRedo(); else e.doUndo(); };
        bool ok = e.shadow == (forward ? before : after);
        if (scenario == 4) {
            const auto ram = e.shadow;
            e.switchPage((mode + 1) % 4, !page);
            e.beginStroke();
            edit(8, 0x44);
            e.commitStroke();
            e.switchPage(mode, page);
            e.shadow = ram; // Stand in for the host's page refresh.
        } else {
            const int conflict = scenario == 1 ? 0 : scenario == 2 ? main : main + 1;
            expected[conflict] = e.shadow[conflict] = 0x77;
            const auto live = e.shadow;
            replay();
            ok &= e.shadow == live && e.refusedReplay_ == (forward ? 1 : -1);
        }
        replay();
        ok &= e.shadow == expected && !e.refusedReplay_ &&
              e.undo.size() == unsigned(forward) && e.redo.size() == unsigned(!forward);
        std::printf("%03d %s mode=%d page=%d %s %s\n", ++id, ok ? "PASS" : "FAIL",
                    mode, 1 + page, forward ? "redo" : "undo",
                    std::array{"aux-only", "guest-aux", "guest-main", "repeated", "park"}[scenario]);
        failures += !ok;
    }
    return failures || id != 48;
}

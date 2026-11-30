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

// page_monitor_policy — the Page Monitor's rules (hgrpaint/PageMonitor.h),
// with no ImGui and no GL:
//
//   * the page list both windows share: ten pages, TEXT offered only where a
//     text pipeline is, the double modes only with an aux bank — so the
//     Paint editor (no TEXT) paints eight and a ][+ host four;
//   * the defaults the owner chose (2026-11-29): split, pane A on the page
//     on screen, pane B on the page NOT displayed;
//   * what a pane shows: the page on screen, the page not displayed (same
//     mode, the other page — including a TEXT screen, and a screen whose
//     80STORE pins page 1), a picked page that stays put whatever the screen
//     does, and a followed pane that keeps its last page;
//   * the settings form: every pane round-trips, a hand-edited or foreign
//     value falls back to the default, a page the host cannot draw too.

#include "hgrpaint/PageMonitor.h"

#include <cstdio>
#include <string_view>

namespace hp = hgrpaint;

namespace {

int failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

bool same(const hp::PaneChoice& a, const hp::PaneChoice& b)
{
    return a.follow == b.follow && a.mode == b.mode && a.page2 == b.page2;
}

int offered(bool dbl, bool text)
{
    int n = 0;
    for (const hp::VideoPageEntry& e : hp::kVideoPages) n += hp::videoPageOffered(e, dbl, text);
    return n;
}

void testPageList()
{
    CHECK(hp::kVideoPageCount == 10);
    CHECK(offered(true, true) == 10);     // the Page Monitor on a //e
    CHECK(offered(true, false) == 8);     // the Paint editor: TEXT is not painted
    CHECK(offered(false, true) == 6);     // a ][+: no DHGR / DLGR
    CHECK(offered(false, false) == 4);
    // Every mode on both pages, once, page 1 first.
    for (int mode = 0; mode <= 4; ++mode) {
        int seen = 0;
        for (int i = 0; i < hp::kVideoPageCount; ++i) {
            const hp::VideoPageEntry& e = hp::kVideoPages[i];
            if (e.mode != mode) continue;
            ++seen;
            CHECK(e.page2 == (seen == 2));
            CHECK(e.label && e.tip);
        }
        CHECK(seen == 2);
    }
    CHECK(std::string_view(hp::videoPageLabel(4, true)) == "TEXT2");
    CHECK(std::string_view(hp::videoPageLabel(2, false)) == "DHGR");
    CHECK(std::string_view(hp::videoPageLabel(7, false)) == "?");
}

void testDefaults()
{
    // Owner, 2026-11-29: the window opens split, the page on screen beside
    // the page not displayed.
    CHECK(hp::kDefaultSplit);
    CHECK(hp::kDefaultPaneA.follow == hp::PaneFollow::OnScreen);
    CHECK(hp::kDefaultPaneB.follow == hp::PaneFollow::NotDisplayed);
    // On HGR page 1 that is HGR page 1 | HGR page 2.
    hp::PaneChoice a = hp::kDefaultPaneA, b = hp::kDefaultPaneB;
    const hp::VideoPage on{0, false};
    const hp::VideoPage va = hp::followPane(a, on), vb = hp::followPane(b, on);
    CHECK(va.mode == 0 && !va.page2);
    CHECK(vb.mode == 0 && vb.page2);
}

void testFollow()
{
    // The page not displayed: same mode, the other page — whichever is up.
    hp::PaneChoice c{hp::PaneFollow::NotDisplayed, 0, false};
    hp::VideoPage v = hp::followPane(c, hp::VideoPage{2, true});    // DHGR page 2 up
    CHECK(v.mode == 2 && !v.page2);
    v = hp::followPane(c, hp::VideoPage{4, false});                 // TEXT page 1 up
    CHECK(v.mode == 4 && v.page2);
    // 80STORE on: PAGE2 selects aux, the scanned page stays 1, so the page
    // not displayed is page 2 (scannedVideoPage folds 80STORE in first).
    const hp::VideoPage on80 = hp::scannedVideoPage(false, true, true, true, false, true, true);
    CHECK(on80.mode == 0 && !on80.page2);
    v = hp::followPane(c, on80);
    CHECK(v.mode == 0 && v.page2);

    // The page on screen follows every flip.
    hp::PaneChoice s = hp::kDefaultPaneA;
    CHECK(hp::followPane(s, hp::VideoPage{0, true}).page2);
    CHECK(!hp::followPane(s, hp::VideoPage{0, false}).page2);
    // ... and remembers the last one: a host that stops reporting leaves the
    // pane on it (the window only calls followPane while it knows the screen).
    CHECK(s.mode == 0 && !s.page2);

    // A picked page stays put whatever the screen does.
    hp::PaneChoice p = hp::kDefaultPaneA;
    hp::pickPage(p, 4, true);
    CHECK(p.follow == hp::PaneFollow::Picked);
    v = hp::followPane(p, hp::VideoPage{0, false});
    CHECK(v.mode == 4 && v.page2);
    v = hp::followPane(p, hp::VideoPage{2, true});
    CHECK(v.mode == 4 && v.page2);
}

void testSettingsForm()
{
    // The documented numbers, readable in state.cfg.
    CHECK(hp::encodePane(hp::kDefaultPaneA) == 100);
    CHECK(hp::encodePane(hp::kDefaultPaneB) == 201);
    CHECK(hp::encodePane(hp::PaneChoice{hp::PaneFollow::Picked, 4, true}) == 41);

    // Every pane round-trips on a host that draws everything.
    for (int f = 0; f <= 2; ++f)
        for (int mode = 0; mode <= 4; ++mode)
            for (int pg = 0; pg < 2; ++pg) {
                const hp::PaneChoice c{static_cast<hp::PaneFollow>(f), mode, pg == 1};
                CHECK(same(hp::decodePane(hp::encodePane(c), hp::kDefaultPaneB, true, true), c));
            }

    // Anything else is the fallback: out of range, a sixth mode, a page 3.
    for (int bad : {-1, 300, 999, 50, 12, 109, 252})
        CHECK(same(hp::decodePane(bad, hp::kDefaultPaneB, true, true), hp::kDefaultPaneB));

    // A page this host cannot draw is the fallback too, picked or followed:
    // DHGR with no aux bank, TEXT with no text pipeline.
    CHECK(same(hp::decodePane(20, hp::kDefaultPaneA, false, true), hp::kDefaultPaneA));
    CHECK(same(hp::decodePane(221, hp::kDefaultPaneA, false, true), hp::kDefaultPaneA));
    CHECK(same(hp::decodePane(40, hp::kDefaultPaneA, true, false), hp::kDefaultPaneA));
    CHECK(same(hp::decodePane(11, hp::kDefaultPaneA, false, false),
               (hp::PaneChoice{hp::PaneFollow::Picked, 1, true})));

    // The zoom: Fit (0) to 4x.
    CHECK(hp::clampZoom(-3) == 0 && hp::clampZoom(0) == 0);
    CHECK(hp::clampZoom(3) == 3 && hp::clampZoom(hp::kZoomMax + 5) == hp::kZoomMax);
}

} // namespace

int main()
{
    testPageList();
    testDefaults();
    testFollow();
    testSettingsForm();
    if (failures) {
        std::printf("page_monitor_policy: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("page_monitor_policy: all checks passed\n");
    return 0;
}

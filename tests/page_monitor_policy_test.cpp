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
//     value falls back to the default, a page the host cannot draw too;
//   * the editors' page rows: page 2 under 80STORE needs 80STORE off to be
//     shown, page 1 and a ][ / ][+ never (pagePickNeeds80StoreOff); and the
//     notice when the program takes the picked page off the screen
//     (shownPageLoss / shownPageNotice): exactly when it is gone, per cause,
//     never 80STORE on a ][ / ][+; and a pick whose switches are all in
//     place already, which writes nothing (pickAlreadyShown).

#include "hgrpaint/PageMonitor.h"

#include <cstdio>
#include <string>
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

// The editors' page rows (2026-12-02): a page picked to be SHOWN is on the
// screen afterwards. With 80STORE on, PAGE2 is a memory switch, so page 2
// needs 80STORE off first; page 1 and a ][ / ][+ never do — in every mode.
void testPagePickUnder80Store()
{
    struct Mode { bool text, hires, col80, an3Off; };
    const Mode modes[] = {
        {true, false, false, false},  {true, false, true, false},   // TEXT 40 / 80
        {false, false, false, false}, {false, true, false, false},  // GR / HGR
        {false, true, true, true},    {false, false, true, true},   // DHGR / DLGR
    };
    for (const Mode& m : modes)
        for (int iie = 0; iie < 2; ++iie)
            for (int store80 = 0; store80 < 2; ++store80)
                for (int page2 = 0; page2 < 2; ++page2) {
                    const bool off = hp::pagePickNeeds80StoreOff(page2 != 0, store80 != 0, iie != 0);
                    const bool after80 = store80 && !off;
                    const hp::VideoPage shown = hp::scannedVideoPage(m.text, m.hires, page2 != 0, m.col80,
                                                                     m.an3Off, after80, iie != 0);
                    CHECK(shown.page2 == (page2 != 0));        // the pick is on the screen
                    // ... and 80STORE is touched only when it had to be.
                    const hp::VideoPage untouched = hp::scannedVideoPage(m.text, m.hires, page2 != 0, m.col80,
                                                                         m.an3Off, store80 != 0, iie != 0);
                    CHECK(off == (untouched.page2 != (page2 != 0)));
                }
    CHECK(!hp::pagePickNeeds80StoreOff(false, true, true));   // page 1: never
    CHECK(!hp::pagePickNeeds80StoreOff(true, true, false));   // a ][+: no 80STORE
    CHECK(hp::pagePickNeeds80StoreOff(true, true, true));
}

// After a pick, the program may change a switch behind the editor. The
// notice appears exactly when the page on screen is not the picked one,
// says why, and never blames 80STORE on a ][ / ][+.
void testShownPageLoss()
{
    using L = hp::ShownPageLoss;
    struct Sw { bool text, hires, col80, an3Off; };
    // The switches each editor mode is shown with (setDisplayMode*).
    auto shownWith = [](int mode, bool col80Text) -> Sw {
        switch (mode) {
        case 0: return {false, true, false, false};
        case 1: return {false, false, false, false};
        case 2: return {false, true, true, true};
        case 3: return {false, false, true, true};
        default: return {true, false, col80Text, false};
        }
    };
    for (int iie = 0; iie < 2; ++iie)
        for (int want = 0; want <= 4; ++want)
            for (int wp = 0; wp < 2; ++wp)
                for (int wc = 0; wc < 2; ++wc) {
                    if ((want == 2 || want == 3 || wc) && !iie) continue;   // no aux on a ][+
                    // Every live state: mode, PAGE2, 80STORE, 80COL for TEXT.
                    for (int live = 0; live <= 4; ++live)
                        for (int lp = 0; lp < 2; ++lp)
                            for (int ls = 0; ls < 2; ++ls)
                                for (int lc = 0; lc < 2; ++lc) {
                                    if ((live == 2 || live == 3 || lc || ls) && !iie) continue;
                                    const Sw s = shownWith(live, lc != 0);
                                    const L why = hp::shownPageLoss(want, wp != 0, wc != 0, s.text, s.hires,
                                                                    lp != 0, s.col80, s.an3Off, ls != 0, iie != 0);
                                    const hp::VideoPage on = hp::scannedVideoPage(s.text, s.hires, lp != 0, s.col80,
                                                                                  s.an3Off, ls != 0, iie != 0);
                                    const bool same = on.mode == want && on.page2 == (wp != 0) &&
                                                      !(want == 4 && iie && s.col80 != (wc != 0));
                                    CHECK((why == L::None) == same);
                                    if (why == L::Store80) CHECK(iie && ls && wp);
                                    if (why == L::Mode) CHECK(on.mode != want);
                                    if (why == L::Page) CHECK(on.mode == want && on.page2 != (wp != 0));
                                    const std::string n = hp::shownPageNotice(why, want, wp != 0, wc != 0, on,
                                                                              s.col80);
                                    CHECK(n.empty() == (why == L::None));
                                }
                }
    // The causes, one by one.
    CHECK(hp::shownPageLoss(4, true, false, true, false, true, false, false, true, true) == L::Store80);
    CHECK(hp::shownPageLoss(0, true, false, false, true, false, false, false, false, true) == L::Page);
    CHECK(hp::shownPageLoss(0, true, false, true, false, true, false, false, false, true) == L::Mode);
    CHECK(hp::shownPageLoss(4, false, true, true, false, false, false, false, false, true) == L::Columns);
    CHECK(hp::shownPageLoss(0, true, false, false, true, true, false, false, true, false) == L::None);  // ][+
    CHECK(hp::shownPageNotice(L::Store80, 4, true, false, {4, false}, false) ==
          "The program switched 80STORE back on: page 2 is no longer on screen");
    CHECK(hp::shownPageNotice(L::Mode, 0, true, false, {4, false}, false) ==
          "The program switched the screen to TEXT: HGR2 is no longer on screen");
}

// "Keep this page on screen", the PageHold state alone: off until armed,
// acts on a loss only (nothing for 80STORE on a ][ / ][+), released by
// release() — what unticking and the window closing or hiding call — and
// by a machine-restart count that moved. The steps the editors run with the
// host (testPageHoldSteps) and the host's own guard (paint_ui_probe, which
// builds the real Pom2HgrPaintHost) are pinned apart.
void testPageHold()
{
    using L = hp::ShownPageLoss;
    hp::PageHold h;
    CHECK(!h.armed);                                       // off by default
    CHECK(!h.shouldAct(L::Store80) && !h.shouldAct(L::Mode));
    h.arm(7);
    CHECK(h.armed && !h.releasedByRestart(7));             // same machine: still held
    CHECK(!h.shouldAct(L::None));                          // shown: not one write
    for (L l : {L::Store80, L::Page, L::Mode, L::Columns}) CHECK(h.shouldAct(l));
    // A ][+ with 80STORE "on" and page 2 picked has no loss: nothing to do.
    CHECK(!h.shouldAct(hp::shownPageLoss(0, true, false, false, true, true, false, false, true, false)));
    // A //e that turned 80STORE back on: the hold acts.
    CHECK(h.shouldAct(hp::shownPageLoss(0, true, false, false, true, true, false, false, true, true)));
    // Released by a restart — a reset, a profile switch, a session load, a
    // rewind / Step Back all move the count — once, and for good.
    CHECK(h.releasedByRestart(8));
    CHECK(!h.armed && !h.shouldAct(L::Page) && !h.releasedByRestart(9));
    // Released by unticking / the window closing (both call release()).
    h.arm(9);
    h.release();
    CHECK(!h.armed && !h.shouldAct(L::Mode));
    // Re-armed later: it takes the count as it is then.
    h.arm(12);
    CHECK(!h.releasedByRestart(12) && h.shouldAct(L::Page));
}

// The editors' hold steps (armPageHold / stepPageHold / releasePageHold,
// HgrPaintModel.h) against a fake host that counts its writes: no host call
// at all while the page is shown; one per frame while it is lost; ONE hold
// per host (the other editor's lets go, with a message); a restart releases
// it and drops the ownership; release() by the owner frees the host.
namespace {
struct FakeHost {
    enum class HoldResult : uint8_t { NotNeeded, Applied, Suspended };
    uint64_t restarts = 0;
    const void* owner = nullptr;
    int calls = 0;
    bool suspend = false;
    uint64_t lastArmCount = 0;
    uint64_t machineRestarts() const { return restarts; }
    const void* holdOwner() const { return owner; }
    void setHoldOwner(const void* o) { owner = o; }
    HoldResult holdShownPage(int, bool, bool, uint64_t armedAt, std::string& why)
    {
        ++calls;
        lastArmCount = armedAt;
        if (suspend) { why = "the machine is stopped"; return HoldResult::Suspended; }
        return HoldResult::Applied;
    }
};
} // namespace

void testPageHoldSteps()
{
    using L = hp::ShownPageLoss;
    FakeHost host;
    int paint = 0, text = 0;                       // two editors: their addresses are the owners
    hp::PageHold a, b;
    std::string released;
    host.restarts = 5;
    hp::armPageHold(&host, a, &paint);
    CHECK(a.armed && host.owner == &paint && a.restartsAtArm == 5);
    // Shown: no host call, the steady line.
    CHECK(hp::stepPageHold(&host, a, &paint, L::None, 0, true, false, released) ==
          "Held on screen (overriding the program)");
    CHECK(host.calls == 0 && released.empty());
    // Lost: one call per frame, with the count taken at arm time.
    hp::stepPageHold(&host, a, &paint, L::Store80, 0, true, false, released);
    hp::stepPageHold(&host, a, &paint, L::Page, 0, true, false, released);
    CHECK(host.calls == 2 && host.lastArmCount == 5);
    // Suspended by the host: said, still armed.
    host.suspend = true;
    CHECK(hp::stepPageHold(&host, a, &paint, L::Mode, 0, true, false, released) ==
          "Hold paused: the machine is stopped");
    CHECK(a.armed);
    host.suspend = false;
    // The other editor arms: ONE hold — the first lets go, visibly, and
    // makes no call.
    hp::armPageHold(&host, b, &text);
    const int before = host.calls;
    CHECK(hp::stepPageHold(&host, a, &paint, L::Page, 0, true, false, released).empty());
    CHECK(!a.armed && host.calls == before && !released.empty() && host.owner == &text);
    // A restart releases the owner's hold and frees the host.
    released.clear();
    host.restarts = 6;
    CHECK(hp::stepPageHold(&host, b, &text, L::Page, 4, false, false, released).empty());
    CHECK(!b.armed && host.owner == nullptr && host.calls == before && !released.empty());
    // Unticking (release) by the owner frees the host; by a non-owner it
    // leaves the other's ownership alone.
    hp::armPageHold(&host, b, &text);
    hp::releasePageHold(&host, a, &paint);
    CHECK(host.owner == &text);
    hp::releasePageHold(&host, b, &text);
    CHECK(!b.armed && host.owner == nullptr);
    // An unarmed hold does nothing at all.
    CHECK(hp::stepPageHold(&host, b, &text, L::Mode, 4, false, false, released).empty());
}

// Zooming a scrolled canvas about a point keeps that point of the page
// where it is (zoomAnchorScroll; the Paint editor's old formula forgot the
// scroll and jumped by it — bug hunt r5 paint 1, proof hunt5/paint/wheel.cpp).
void testZoomAnchor()
{
    for (float scroll : {0.0f, 500.0f, 1234.5f})
        for (float winX : {0.0f, 37.0f})
            for (float anchor : {10.0f, 300.0f, 799.0f})
                for (float oldS : {3.0f, 4.0f})
                    for (float newS : {2.0f, 6.0f, 16.0f}) {
                        const float origin = winX - scroll;                 // the page origin on screen
                        const float logical = (anchor - origin) / oldS;      // the page point under the anchor
                        const float s2 = hp::zoomAnchorScroll(scroll, anchor - origin, oldS, newS);
                        const float after = (anchor - (winX - s2)) / newS;  // the point under it after
                        CHECK(after - logical < 1e-3f && logical - after < 1e-3f);
                    }
    // The old formula is exactly the one that forgot the scroll.
    CHECK(hp::zoomAnchorScroll(500.0f, 300.0f, 4.0f, 6.0f) - (300.0f / 4.0f * 6.0f - 300.0f) == 500.0f);
}

// A pick whose switches are all in place writes nothing, so it is no change
// by hand (Pom2HgrPaintHost::showPage): pickAlreadyShown is true EXACTLY
// when applying the pick — the host's applyDisplayLocked, modelled here —
// would leave every switch as it is, over every switch state.
void testPickAlreadyShown()
{
    struct S { bool text, mixed, hires, page2, col80, an3Off, store80; };
    auto apply = [](S s, int mode, bool p2, bool c80, bool iie) {
        const bool dbl = mode == 2 || mode == 3;
        s.text = mode == 4;
        s.mixed = false;
        if (hp::pagePickNeeds80StoreOff(p2, s.store80, iie)) s.store80 = false;
        s.page2 = p2;
        if (mode != 4) s.hires = mode == 0 || mode == 2;
        if (iie) { s.col80 = dbl || (mode == 4 && c80); s.an3Off = dbl; }
        return s;
    };
    auto eq = [](const S& a, const S& b) {
        return a.text == b.text && a.mixed == b.mixed && a.hires == b.hires && a.page2 == b.page2 &&
               a.col80 == b.col80 && a.an3Off == b.an3Off && a.store80 == b.store80;
    };
    int already = 0;
    for (int iie = 0; iie < 2; ++iie)
        for (int mode = 0; mode <= 4; ++mode)
            for (int p2 = 0; p2 < 2; ++p2)
                for (int c80 = 0; c80 < 2; ++c80)
                    for (int bits = 0; bits < 128; ++bits) {
                        if ((mode == 2 || mode == 3) && !iie) continue;   // refused before
                        const S s{(bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0, (bits & 8) != 0,
                                  (bits & 16) != 0, (bits & 32) != 0, (bits & 64) != 0};
                        if (!iie && (s.col80 || s.an3Off || s.store80)) continue;   // a ][+ has none
                        const S after = apply(s, mode, p2 != 0, c80 != 0, iie != 0);
                        const bool shown = hp::pickAlreadyShown(mode, p2 != 0, c80 != 0, s.text, s.mixed,
                                                                s.hires, s.page2, s.col80, s.an3Off,
                                                                s.store80, iie != 0);
                        CHECK(shown == eq(s, after));
                        CHECK(hp::pickAlreadyShown(mode, p2 != 0, c80 != 0, after.text, after.mixed,
                                                   after.hires, after.page2, after.col80, after.an3Off,
                                                   after.store80, iie != 0));
                        already += shown;
                    }
    CHECK(already > 0);
    // MIXED on is a change (the pick turns it off), though the page is shown.
    CHECK(!hp::pickAlreadyShown(0, false, false, false, true, true, false, false, false, false, true));
    CHECK(hp::pickAlreadyShown(0, false, false, false, false, true, false, false, false, false, true));
}

int main()
{
    testPageList();
    testDefaults();
    testFollow();
    testSettingsForm();
    testPagePickUnder80Store();
    testShownPageLoss();
    testPageHold();
    testPageHoldSteps();
    testZoomAnchor();
    testPickAlreadyShown();
    if (failures) {
        std::printf("page_monitor_policy: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("page_monitor_policy: all checks passed\n");
    return 0;
}

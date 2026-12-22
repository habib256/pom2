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
//     loss of the picked page when the program takes it off the screen
//     (shownPageLoss, what the hold acts on): exactly when it is gone, per cause,
//     never 80STORE on a ][ / ][+; the switches the hold writes to show a
//     page (pickSwitches); and the record of what the PROGRAM set, which
//     the hold puts back when it lets go (HeldDisplay) — Grouik's report of
//     2026-12-22: the editors must never leave their page on the screen.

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

// After a pick, the program may change a switch behind the editor. The loss
// is reported exactly when the page on screen is not the picked one, with
// its cause, and never blames 80STORE on a ][ / ][+.
void testShownPageLoss()
{
    using L = hp::ShownPageLoss;
    struct Sw { bool text, hires, col80, an3Off; };
    // The switches each editor mode is shown with (pickSwitches).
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
                                }
                }
    // The causes, one by one.
    CHECK(hp::shownPageLoss(4, true, false, true, false, true, false, false, true, true) == L::Store80);
    CHECK(hp::shownPageLoss(0, true, false, false, true, false, false, false, false, true) == L::Page);
    CHECK(hp::shownPageLoss(0, true, false, true, false, true, false, false, false, true) == L::Mode);
    CHECK(hp::shownPageLoss(4, false, true, true, false, false, false, false, false, true) == L::Columns);
    CHECK(hp::shownPageLoss(0, true, false, false, true, true, false, false, true, false) == L::None);  // ][+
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
    int releases = 0;                              // releaseShownPage calls
    uint64_t machineRestarts() const { return restarts; }
    void releaseShownPage() { ++releases; }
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
    // makes no call: the host's record of the program's display goes on
    // with the new owner (no releaseShownPage).
    hp::armPageHold(&host, b, &text);
    const int before = host.calls;
    CHECK(hp::stepPageHold(&host, a, &paint, L::Page, 0, true, false, released).empty());
    CHECK(!a.armed && host.calls == before && !released.empty() && host.owner == &text);
    CHECK(host.releases == 0);
    // A restart releases the owner's hold and frees the host, which is told
    // (and, its record being from before the restart, writes nothing).
    released.clear();
    host.restarts = 6;
    CHECK(hp::stepPageHold(&host, b, &text, L::Page, 4, false, false, released).empty());
    CHECK(!b.armed && host.owner == nullptr && host.calls == before && !released.empty());
    CHECK(host.releases == 1);
    // Unticking (release) by the owner frees the host and puts the
    // program's display back; by a non-owner it leaves the other's
    // ownership alone and puts nothing back.
    hp::armPageHold(&host, b, &text);
    hp::releasePageHold(&host, a, &paint);
    CHECK(host.owner == &text && host.releases == 1);
    hp::releasePageHold(&host, b, &text);
    CHECK(!b.armed && host.owner == nullptr && host.releases == 2);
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

// The switches the hold writes to show a page (pickSwitches), over every
// switch state: exactly the set the host used to write for a pick (TEXT /
// GRAPHICS, MIXED off, 80STORE off for page 2 under 80STORE, PAGE2, LORES /
// HIRES but not for TEXT, and on a //e 80COL and DHIRES), modelled here; the
// page is then the one scanned; applying it again changes nothing (the host
// writes only what differs, so a second pass writes nothing at all).
void testPickSwitches()
{
    auto apply = [](hp::DisplaySwitches s, int mode, bool p2, bool c80, bool iie) {
        const bool dbl = mode == 2 || mode == 3;
        s.text = mode == 4;
        s.mixed = false;
        if (hp::pagePickNeeds80StoreOff(p2, s.store80, iie)) s.store80 = false;
        s.page2 = p2;
        if (mode != 4) s.hires = mode == 0 || mode == 2;
        if (iie) { s.col80 = dbl || (mode == 4 && c80); s.dhgr = dbl; }
        return s;
    };
    int unchanged = 0;
    for (int iie = 0; iie < 2; ++iie)
        for (int mode = 0; mode <= 4; ++mode)
            for (int p2 = 0; p2 < 2; ++p2)
                for (int c80 = 0; c80 < 2; ++c80)
                    for (int bits = 0; bits < 128; ++bits) {
                        if ((mode == 2 || mode == 3) && !iie) continue;   // refused before
                        hp::DisplaySwitches s;
                        s.text = bits & 1; s.mixed = bits & 2; s.hires = bits & 4; s.page2 = bits & 8;
                        s.col80 = bits & 16; s.dhgr = bits & 32; s.store80 = bits & 64;
                        if (!iie && (s.col80 || s.dhgr || s.store80)) continue;   // a ][+ has none
                        const hp::DisplaySwitches to = hp::pickSwitches(mode, p2 != 0, c80 != 0, s, iie != 0);
                        CHECK(hp::sameSwitches(to, apply(s, mode, p2 != 0, c80 != 0, iie != 0)));
                        CHECK(hp::sameSwitches(hp::pickSwitches(mode, p2 != 0, c80 != 0, to, iie != 0), to));
                        CHECK(hp::shownPageLoss(mode, p2 != 0, c80 != 0, to.text, to.hires, to.page2, to.col80,
                                                to.dhgr, to.store80, iie != 0) == hp::ShownPageLoss::None);
                        if (!iie) CHECK(!to.col80 && !to.dhgr && !to.store80);
                        unchanged += hp::sameSwitches(to, s);
                    }
    CHECK(unchanged > 0);
    // MIXED on is a change (the pick turns it off), though the page is shown.
    hp::DisplaySwitches mixedHgr;
    mixedHgr.text = false; mixedHgr.mixed = true; mixedHgr.hires = true;
    CHECK(!hp::sameSwitches(hp::pickSwitches(0, false, false, mixedHgr, true), mixedHgr));
}

// What the program set, kept while the hold overrides it (HeldDisplay): the
// release puts back the PROGRAM's display — not the editor's page, not the
// screen as it was when the hold was armed when the program changed mode
// since — and a restart writes nothing.
void testHeldDisplay()
{
    using S = hp::DisplaySwitches;
    auto sw = [](bool text, bool mixed, bool page2, bool hires, bool col80, bool dhgr, bool store80) {
        S s;
        s.text = text; s.mixed = mixed; s.page2 = page2; s.hires = hires;
        s.col80 = col80; s.dhgr = dhgr; s.store80 = store80;
        return s;
    };
    const S program = sw(false, true, false, true, true, false, true);   // HGR mixed, 80 col firmware's 80STORE
    hp::HeldDisplay h;
    S to;
    // Nothing held: nothing to put back.
    CHECK(!h.release(program, 0, to));
    // The hold shows DHGR page 2 (80STORE off for it); released at once.
    S live = program;
    h.beforeWrite(live, 3);
    live = hp::pickSwitches(2, true, false, live, true);
    h.afterWrite(live);
    CHECK(h.active && h.release(live, 3, to) && hp::sameSwitches(to, program) && !h.active);
    // The program changes mode while held (TEXT on, 80STORE on again): the
    // hold re-applies on the loss, keeping what the program wrote first;
    // the release gives the program's LAST display, not the one at arm time.
    live = program;
    h.beforeWrite(live, 3);
    live = hp::pickSwitches(2, true, false, live, true);
    h.afterWrite(live);
    live.text = true; live.store80 = true;                       // the program writes
    h.beforeWrite(live, 3);
    live = hp::pickSwitches(2, true, false, live, true);
    h.afterWrite(live);
    S expected = program;
    expected.text = true;
    CHECK(h.release(live, 3, to) && hp::sameSwitches(to, expected));
    // The program flips back to page 1 while held (HGR2 held): that switch
    // is its own, and the ones it never touched come back as it had them
    // (MIXED on, 80STORE on, though the hold had turned them off).
    live = program;
    h.beforeWrite(live, 3);
    live = hp::pickSwitches(0, true, false, live, true);
    h.afterWrite(live);
    live.page2 = false;                                          // the program writes $C054
    expected = program;
    CHECK(h.release(live, 3, to) && hp::sameSwitches(to, expected));
    // The program already shows its own display at release: nothing to write.
    live = program;
    h.beforeWrite(live, 3);
    h.afterWrite(hp::pickSwitches(1, false, false, live, true));
    CHECK(!h.release(program, 3, to) && !h.active);
    // A restart since the record began: nothing written, the record gone.
    live = program;
    h.beforeWrite(live, 3);
    live = hp::pickSwitches(4, true, true, live, true);
    h.afterWrite(live);
    CHECK(!h.release(live, 4, to) && !h.active);
    // A hold that starts after a restart starts a fresh record: the program's
    // display is the one after the restart.
    live = program;
    h.beforeWrite(live, 3);
    h.afterWrite(hp::pickSwitches(0, false, false, live, true));
    const S afterReset = sw(true, false, false, false, false, false, false);
    h.beforeWrite(afterReset, 4);
    h.afterWrite(hp::pickSwitches(0, true, false, afterReset, true));
    CHECK(h.release(hp::pickSwitches(0, true, false, afterReset, true), 4, to) &&
          hp::sameSwitches(to, afterReset));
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
    testPickSwitches();
    testHeldDisplay();
    if (failures) {
        std::printf("page_monitor_policy: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("page_monitor_policy: all checks passed\n");
    return 0;
}

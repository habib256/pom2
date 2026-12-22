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

// paint_editor_display — the Paint and Text editors never change what the
// running machine displays, except through the opt-in "Keep this page on
// screen" hold, and the hold gives the PROGRAM's display back when it lets
// go. Grouik's report of 2026-12-22: picking a mode or a page in either
// editor put it on the Apple II screen, and on a program that sets its mode
// once it stayed there.
//
// Both editors are driven through their own render() in a real ImGui
// context with no backend (no GL, no window), over a real
// EmulationController, by a host that forwards the display seam to
// PaintDisplayHold.h — the very code Pom2HgrPaintHost runs (that class
// itself links GL and the native file dialog: paint_ui_probe checks it).
//
//   §1  from four program displays (TEXT 40, HGR mixed, DHGR page 2,
//       80-column TEXT with 80STORE and ALTCHARSET on), every page of the
//       Paint editor's row, a sprite pasted from the Sprite editor on either
//       page, every page and width of the Text editor's and a true open of
//       it leave every display switch, every status read ($C018-$C01F,
//       $C07F, bit 7) and an input recording exactly as they were;
//   §2  the hold (Paint) puts its page on screen, puts it back when the
//       program takes it away, and, unticked, gives back what the program
//       LAST set — not the screen at arm time;
//   §3  hiding the window lets go at once (noteWindowHidden), and so does a
//       frame with no render (the fallback in render());
//   §4  a restart (a hard reset) lets go and writes nothing;
//   §5  the other editor taking the hold keeps the program's record: the
//       Text editor's release gives the program's display back, not the
//       Paint editor's page;
//   §6  with the machine stopped the hold writes nothing at all.

#include "EmulationController.h"
#include "Memory.h"
#include "PaintDisplayHold.h"
#include "hgrpaint/HgrPaintEditor.h"
#include "hgrpaint/HgrPaintModel.h"
#include "hgrpaint/IHgrPaintHost.h"
#include "textpaint/TextEditor.h"

#include "imgui.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunused-function"
#  pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#  pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
#define STBI_WINDOWS_UTF8
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic pop
#endif

namespace hgrpaint {
struct HgrPaintEditorTestAccess {
    static void pick(HgrPaintEditor& e, int mode, bool p2) { e.pickPage(mode, p2); }   // the page row
    static void keep(HgrPaintEditor& e, bool on) { e.setKeepOnScreen(on); }           // View ▸ Keep…
    static bool held(const HgrPaintEditor& e) { return e.hold_.armed; }
};
} // namespace hgrpaint

namespace textpaint {
struct TextEditorTestAccess {
    static void pick(TextEditor& e, bool p2, bool c80) { e.pickPage(p2, c80); }   // page / width buttons
    static void keep(TextEditor& e, bool on) { e.setKeepOnScreen(on); }           // Keep on screen
    static bool held(const TextEditor& e) { return e.hold.armed; }
};
} // namespace textpaint

namespace {

int failures = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

using PA = hgrpaint::HgrPaintEditorTestAccess;
using XA = textpaint::TextEditorTestAccess;

// POM2's display seam, as Pom2HgrPaintHost forwards it; the rest a no-op.
struct Host : hgrpaint::IHgrPaintHost {
    explicit Host(EmulationController& c) : ctrl(c), hold(&c) {}
    EmulationController& ctrl;
    pom2::PaintDisplayHold hold;
    const void* owner = nullptr;
    int pokes = 0, altCharCalls = 0;

    uint64_t machineRestarts() const override
    {
        return pom2::machineRestartEpoch().load(std::memory_order_relaxed);
    }
    HoldResult holdShownPage(int mode, bool page2, bool col80, uint64_t armedAt, std::string& why) override
    {
        return hold.hold(mode, page2, col80, armedAt, why);
    }
    void releaseShownPage() override { hold.release(); }
    const void* holdOwner() const override { return owner; }
    void setHoldOwner(const void* o) override { owner = o; }
    bool liveVideo(LiveVideo& out) const override
    {
        auto st = ctrl.lockState();
        const Memory::DisplayState d = st.memory().getDisplayState();
        out.text = d.textMode; out.mixed = d.mixedMode; out.hires = d.hiRes; out.page2 = d.page2;
        out.col80 = d.eightyCol; out.an3Off = d.dhgr; out.store80 = d.eightyStore; out.altChar = d.altChar;
        out.iie = st.memory().isIIE();
        return true;
    }
    bool supportsDhgr() const override
    {
        auto st = ctrl.lockState();
        return st.memory().isIIE();
    }
    bool supportsTextPages() const override { return true; }
    bool setAltCharSet(bool) override { ++altCharCalls; return false; }
    void pokeByte(uint16_t, uint8_t) override { ++pokes; }
    void pokeAuxByte(uint16_t, uint8_t) override { ++pokes; }
    void renderHgrPage(const uint8_t*, uint32_t*, bool, bool) override {}
    bool loadImage(const std::string&, uint16_t, std::string& e) override { e = "no"; return false; }
    bool saveImage(const std::string&, uint16_t, int, std::string& e) override { e = "no"; return false; }
    bool savePng(const std::string&, const uint32_t*, int, int, std::string& e) override { e = "no"; return false; }
    // A texture handle that is not null, so the draw lists take an image.
    void* uploadTexture(void* tex, const void*, int, int, bool) override
    {
        return tex ? tex : reinterpret_cast<void*>(static_cast<uintptr_t>(1));
    }
    ImTextureID textureToImTexture(void*) const override { return static_cast<ImTextureID>(1); }
};

// What the guest and the screen see: every display latch, and bit 7 of each
// status read a program makes.
using Seen = std::array<uint8_t, 20>;
Seen seen(EmulationController& ctrl)
{
    auto st = ctrl.lockState();
    Memory& mem = st.memory();
    const Memory::DisplayState d = mem.getDisplayState();
    Seen s{};
    int i = 0;
    for (bool b : {d.textMode, d.mixedMode, d.page2, d.hiRes, d.eightyCol, d.an3, d.altChar, d.dhgr,
                   d.eightyStore, d.an0, d.an2})
        s[static_cast<size_t>(i++)] = b ? 1 : 0;
    for (uint16_t a : {0xC018, 0xC01A, 0xC01B, 0xC01C, 0xC01D, 0xC01E, 0xC01F, 0xC07F})
        s[static_cast<size_t>(i++)] = mem.memRead(a) & 0x80;
    s[static_cast<size_t>(i)] = mem.isIIE() ? 1 : 0;
    return s;
}

// A program sets its display: plain bus writes, as its STA $C0xx would.
void program(EmulationController& ctrl, const std::vector<uint16_t>& switches)
{
    auto st = ctrl.lockState();
    for (uint16_t a : switches) st.memory().memWrite(a, 0);
}

hgrpaint::VideoPage scanned(EmulationController& ctrl)
{
    auto st = ctrl.lockState();
    const Memory::DisplayState d = st.memory().getDisplayState();
    return hgrpaint::scannedVideoPage(d.textMode, d.hiRes, d.page2, d.eightyCol, d.dhgr, d.eightyStore,
                                      st.memory().isIIE());
}

std::vector<uint8_t> g_main(0x10000, 0xA0), g_aux(0x10000, 0xA0);

// One UI frame: each editor given is drawn in its own window, as POM2 does.
void frame(hgrpaint::HgrPaintEditor* paint, textpaint::TextEditor* text)
{
    ImGui::NewFrame();
    if (paint) {
        ImGui::SetNextWindowSize(ImVec2(1100, 800));
        ImGui::Begin("Paint Editor###HGR Paint Editor");
        paint->render(g_main, &g_aux);
        ImGui::End();
    }
    if (text) {
        ImGui::SetNextWindowSize(ImVec2(900, 700));
        ImGui::Begin("Text Editor###TextEditor");
        text->noteWindowOpen(true);
        text->render(g_main, &g_aux);
        ImGui::End();
    }
    ImGui::Render();
}

// §1 — no pick in either editor touches the machine.
void testPicksTouchNothing(EmulationController& ctrl, Host& host,
                           hgrpaint::HgrPaintEditor& paint, textpaint::TextEditor& text)
{
    struct Start { const char* name; std::vector<uint16_t> switches; };
    const Start starts[] = {
        {"TEXT 40, page 1", {0xC000, 0xC00C, 0xC00E, 0xC051, 0xC052, 0xC054, 0xC056, 0xC05F}},
        {"HGR mixed, page 1 (Applesoft HGR)", {0xC000, 0xC00C, 0xC050, 0xC053, 0xC054, 0xC057, 0xC05F}},
        {"DHGR page 2", {0xC000, 0xC00D, 0xC050, 0xC052, 0xC055, 0xC057, 0xC05E}},
        {"TEXT 80, 80STORE and ALTCHARSET on", {0xC001, 0xC00D, 0xC00F, 0xC051, 0xC052, 0xC054, 0xC05F}},
    };
    for (const Start& s : starts) {
        program(ctrl, s.switches);
        frame(&paint, &text);                       // the editors open on this display
        const Seen before = seen(ctrl);
        std::string err;
        bool rec = false;
        {
            auto st = ctrl.lockState();
            rec = ctrl.beginInputRecordingLocked(err);
        }
        CHECK(rec);
        for (int mode = 0; mode <= 3; ++mode)
            for (int p2 = 0; p2 < 2; ++p2) {
                PA::pick(paint, mode, p2 != 0);
                frame(&paint, &text);
                if (seen(ctrl) != before)
                    std::printf("  after the Paint pick of mode %d page %d on %s\n", mode, p2 + 1, s.name);
                CHECK(seen(ctrl) == before);
            }
        for (int sixteen = 0; sixteen < 2; ++sixteen)
            for (int p2 = 0; p2 < 2; ++p2) {
                hgrpaint::PaintClip clip;
                clip.w = 7; clip.h = 2; clip.sixteen = sixteen != 0;
                clip.px.assign(14, hgrpaint::HgrColor::White);
                clip.idx.assign(14, 15);
                paint.pasteSprite(clip, p2 != 0);   // the Sprite editor's "Send to Paint"
                frame(&paint, &text);
                CHECK(seen(ctrl) == before);
            }
        for (int p2 = 0; p2 < 2; ++p2)
            for (int c80 = 0; c80 < 2; ++c80) {
                XA::pick(text, p2 != 0, c80 != 0);
                frame(&paint, &text);
                if (seen(ctrl) != before)
                    std::printf("  after the Text pick of page %d %d columns on %s\n", p2 + 1,
                                c80 ? 80 : 40, s.name);
                CHECK(seen(ctrl) == before);
            }
        // A true open of the Text editor follows the page on screen: reads only.
        text.noteWindowOpen(false);
        frame(&paint, &text);
        CHECK(seen(ctrl) == before);
        CHECK(host.altCharCalls == 0 && host.pokes == 0);
        CHECK(!PA::held(paint) && !XA::held(text));
        // No pick was a change by hand: the recording went on.
        CHECK(ctrl.inputJournalMode() == EmulationController::InputJournalMode::Recording);
        if (rec) {
            {
                auto st = ctrl.lockState();
                ctrl.endInputJournalLocked("test");
            }
            std::string why;
            (void)ctrl.takeInputRecording(why);
        }
    }
}

// §2-§6 — the hold.
void testHold(EmulationController& ctrl, hgrpaint::HgrPaintEditor& paint, textpaint::TextEditor& text)
{
    // The program: HGR mixed, page 1, 80STORE on (the 80-column firmware's).
    const std::vector<uint16_t> programHgr = {0xC001, 0xC00C, 0xC050, 0xC053, 0xC054, 0xC057, 0xC05F};
    ctrl.setMode(EmulationController::Mode::Running);   // no worker: nothing runs, the mode says free

    // §2 — DHGR page 2 held: on screen at once, again after the program
    // takes it, and unticked, the program's LAST display comes back.
    program(ctrl, programHgr);
    PA::pick(paint, 2, true);
    frame(&paint, nullptr);
    const Seen atArm = seen(ctrl);
    PA::keep(paint, true);
    frame(&paint, nullptr);
    CHECK(PA::held(paint));
    CHECK(scanned(ctrl).mode == 2 && scanned(ctrl).page2);
    program(ctrl, {0xC051, 0xC054});                  // the program: TEXT, page 1
    frame(&paint, nullptr);
    CHECK(scanned(ctrl).mode == 2 && scanned(ctrl).page2);   // held again
    PA::keep(paint, false);
    frame(&paint, nullptr);
    const Seen released = seen(ctrl);
    program(ctrl, programHgr);                        // what the program set, in full…
    program(ctrl, {0xC051, 0xC054});                  // …and since
    CHECK(seen(ctrl) == released);                    // is exactly what came back
    CHECK(released != atArm);                         // not the screen at arm time

    // §3 — hidden: noteWindowHidden lets go at once; a frame with no render
    // lets go on the next render.
    program(ctrl, programHgr);
    const Seen prog = seen(ctrl);
    PA::keep(paint, true);
    frame(&paint, nullptr);
    CHECK(seen(ctrl) != prog);
    paint.noteWindowHidden();
    CHECK(!PA::held(paint) && seen(ctrl) == prog);
    PA::keep(paint, true);
    frame(&paint, nullptr);
    CHECK(seen(ctrl) != prog);
    frame(nullptr, nullptr);                          // the window not drawn
    frame(&paint, nullptr);
    CHECK(!PA::held(paint) && seen(ctrl) == prog);

    // §4 — a reset lets go and writes nothing: the reset's display stands.
    PA::keep(paint, true);
    frame(&paint, nullptr);
    CHECK(seen(ctrl) != prog);
    ctrl.hardReset();
    ctrl.setMode(EmulationController::Mode::Running);
    const Seen afterReset = seen(ctrl);
    frame(&paint, nullptr);
    CHECK(!PA::held(paint));
    CHECK(seen(ctrl) == afterReset);

    // §5 — the Text editor takes the hold over: the Paint editor lets go
    // without a write; the Text editor's release gives the PROGRAM's display.
    program(ctrl, programHgr);
    const Seen prog2 = seen(ctrl);
    PA::pick(paint, 0, true);
    PA::keep(paint, true);
    frame(&paint, &text);
    CHECK(scanned(ctrl).mode == 0 && scanned(ctrl).page2);
    XA::pick(text, true, true);
    XA::keep(text, true);
    frame(&paint, &text);
    CHECK(!PA::held(paint) && XA::held(text));
    CHECK(scanned(ctrl).mode == 4 && scanned(ctrl).page2);
    XA::keep(text, false);
    frame(&paint, &text);
    CHECK(seen(ctrl) == prog2);

    // §6 — stopped: armed, but not one write.
    ctrl.setMode(EmulationController::Mode::Stopped);
    PA::keep(paint, true);
    frame(&paint, nullptr);
    CHECK(PA::held(paint) && seen(ctrl) == prog2);
    PA::keep(paint, false);
    frame(&paint, nullptr);
    CHECK(seen(ctrl) == prog2);
}

} // namespace

int main()
{
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(2200, 1600);
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();
    unsigned char* pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);

    EmulationController ctrl;
    {
        auto st = ctrl.lockState();
        st.memory().setIIEMode(true);
    }
    Host host(ctrl);
    hgrpaint::HgrPaintEditor paint(&host);
    textpaint::TextEditor text(&host);

    testPicksTouchNothing(ctrl, host, paint, text);
    testHold(ctrl, paint, text);

    paint.releaseGL();
    ImGui::DestroyContext();
    if (failures) {
        std::printf("paint_editor_display: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("paint_editor_display: OK\n");
    return 0;
}

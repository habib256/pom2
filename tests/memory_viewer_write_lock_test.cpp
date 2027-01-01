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

// Memory viewer write-path locking-contract test.
//
// The contract (DebugCoordinator, several viewers at once): the machine is
// COPIED under the lock (captureMemoryViewerFrame), each viewer draws from the
// copy with no lock held, and a byte typed in is only STAGED; the host drains
// it with flushPendingWrites(), whose callback takes the lock itself.
//
// The trap: EmulationController::stateMutex() is a plain NON-recursive
// std::mutex. A write callback (edit, Undo, Redo) entered from a render() that
// holds it re-locks it on the same thread: UB, and on glibc the UI thread hangs
// forever holding the lock the CPU worker needs — the whole emulator freezes.
//
// This test drives a real headless Dear ImGui frame: a click selects a byte,
// two hex digits typed over it commit it (the viewer moves on to the next
// byte), and asserts:
//
//   * the write callback is never entered while render() is on the stack
//     (checked by try_lock on the stand-in state mutex);
//   * the staged byte does reach Memory, exactly once, after the flush;
//   * the wheel moves the view by LINES, three a notch, not by whole blocks
//     (Grouik's request).
//
// Headless ImGui: no backend, no GL. NewFrame/Render work as long as the
// atlas is built and DisplaySize/DeltaTime are set.

#include "Pom2MemoryViewer.h"
#include "DisasmListing.h"
#include <vector>
#include "IconsFontAwesome6.h"
#include "Memory.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cassert>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <mutex>

namespace {

constexpr float kWinW = 900.0f;
constexpr float kWinH = 600.0f;

}  // namespace

int main()
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 800.0f);
    io.DeltaTime   = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();
    {
        unsigned char* pixels = nullptr;
        int tw = 0, th = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &tw, &th);
        assert(tw > 0 && th > 0);
    }

    Memory memory;
    MemoryViewer_ImGui viewer;
    pom2::memview::ViewerSettings start;
    start.addr = 0x0300;                 // user RAM: editable
    start.width = 16;
    viewer.setSettings(start);

    // Stand-in for EmulationController::stateMutex() — deliberately the same
    // kind: a plain, NON-recursive std::mutex.
    std::mutex stateMutex;

    int      writeCalls  = 0;
    uint16_t lastAddress = 0;
    uint8_t  lastValue   = 0;

    // Mirror of the sink DebugCoordinator installs: it takes the state
    // mutex so the poke goes through Memory::memWrite like a CPU store.
    viewer.setWriteCallback([&](uint16_t a, uint8_t v, pom2::DebugBank& bank) -> int {
        const auto target = memory.debugBank(a, true);
        if (bank.kind != pom2::DebugBank::Any && bank != target) return -1;
        bank = target;
        const bool lockWasFree = stateMutex.try_lock();
        assert(lockWasFree && "write callback entered with stateMutex held — "
                              "this is the recursive-lock freeze");
        const uint8_t replaced = memory.peekCpuWriteTarget(a);
        memory.memWrite(a, v);
        stateMutex.unlock();
        ++writeCalls;
        lastAddress = a;
        lastValue   = v;
        return replaced;
    });

    // One UI frame, wired like DebugCoordinator::renderMemoryViewers: the
    // copy under the lock, the drawing without it, the flush after.
    MemoryViewerFrame copy;
    MemoryViewer_ImGui::Context context;
    context.resolve = [](std::string_view name, pom2::DebugAddress& at) {
        if (name != "main:$0400") return false;
        at = {0x0400, {pom2::DebugBank::Main}};
        return true;
    };
    float width = kWinW, height = kWinH;
    MemoryViewer_ImGui otherViewer;
    bool otherOpen = false;
    bool gotoFocused = false;
    bool findOpen = false;
    bool horizontalScroll = false;
    ImGuiID undoId = 0, redoId = 0;
    bool sinkEnteredDuringRender = false;
    auto frame = [&]() {
        {
            std::lock_guard<std::mutex> lk(stateMutex);
            captureMemoryViewerFrame(memory, {viewer.source()}, viewer.wantsCode(), copy);
        }
        ImGui::NewFrame();
        ImGui::SetNextWindowPos (ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(width, height));
        ImGui::Begin("Memory viewer", nullptr, ImGuiWindowFlags_NoSavedSettings);
        const int before = writeCalls;
        undoId = ImGui::GetID(ICON_FA_ROTATE_LEFT);
        redoId = ImGui::GetID(ICON_FA_ROTATE_RIGHT);
        viewer.render(copy, context);
        gotoFocused = ImGui::GetActiveID() == ImGui::GetID("##goto");
        findOpen = ImGui::IsPopupOpen("##find");
        horizontalScroll = false;
        for (const ImGuiWindow* child : ImGui::GetCurrentWindow()->DC.ChildWindows)
            if (child->ChildId == ImGui::GetID(viewer.wantsCode() ? "##code" : "##hex"))
                horizontalScroll = child->ScrollbarX;
        if (writeCalls != before) sinkEnteredDuringRender = true;
        ImGui::End();
        if (otherOpen) {
            ImGui::SetNextWindowPos(ImVec2(500.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(450.0f, kWinH));
            ImGui::Begin("Memory viewer 2");
            otherViewer.render(copy, {});
            ImGui::End();
        }
        ImGui::Render();
        viewer.flushPendingWrites();
    };

    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    frame();
    frame();
    assert(viewer.getViewportRange().startAddress == 0x0300);

    // ── The wheel: three rows a notch ───────────────────────────────────
    io.AddMousePosEvent(kWinW * 0.5f, kWinH * 0.5f);
    frame();
    io.AddMouseWheelEvent(0.0f, -1.0f);               // one notch toward the user
    frame();
    assert(viewer.getViewportRange().startAddress == 0x0300 + 3 * 16 &&
           "one notch = three rows of 16 bytes, not a block");
    io.AddMouseWheelEvent(0.0f, 1.0f);
    frame();
    assert(viewer.getViewportRange().startAddress == 0x0300);

    // A short dock with a horizontal scrollbar can leave only one row.
    width = 260;
    height = 145;
    const float savedSize = ImGui::GetStyle().ScrollbarSize;
    ImGui::GetStyle().ScrollbarSize = 32;
    frame(); frame();
    assert(viewer.getViewportRange().endAddress == 0x030F);
    io.AddKeyEvent(ImGuiKey_PageDown, true); frame();
    io.AddKeyEvent(ImGuiKey_PageDown, false); frame();
    assert(viewer.getViewportRange().startAddress == 0x0310);
    io.AddKeyEvent(ImGuiKey_PageUp, true); frame();
    io.AddKeyEvent(ImGuiKey_PageUp, false); frame();
    assert(viewer.getViewportRange().startAddress == 0x0300);
    ImGui::GetStyle().ScrollbarSize = savedSize;
    width = kWinW;
    height = kWinH;
    frame(); frame();

    // ── Click a byte: sweep a line of the grid until one is selected ────
    uint16_t at = 0;
    for (float y = 120.0f; y <= 200.0f && !viewer.cursor(at); y += 4.0f)
        for (float x = 60.0f; x <= 400.0f && !viewer.cursor(at); x += 6.0f) {
            io.AddMousePosEvent(x, y);
            frame();
            io.AddMouseButtonEvent(0, true);   frame();
            io.AddMouseButtonEvent(0, false);  frame();
        }
    assert(viewer.cursor(at) && "no byte selected — grid layout changed?");
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    for (int i = 0; i < 25; ++i) frame();             // the click chain expires

    // ── Type two hex digits over it ─────────────────────────────────────
    auto typeByte = [&](char hi, char lo) {
        io.AddInputCharacter(hi);  frame();
        io.AddInputCharacter(lo);  frame();
    };
    const uint16_t edited = at;
    typeByte('7', 'F');
    assert(!sinkEnteredDuringRender);
    assert(writeCalls == 1);
    assert(lastAddress == edited && lastValue == 0x7F);
    assert(memory.data()[edited] == 0x7F);
    assert(viewer.cursor(at) && at == static_cast<uint16_t>(edited + 1) &&
           "the cursor moves on to the next byte");

    // Continue typing at the next byte without waiting for focus to move.
    io.AddInputCharacter('0');  frame();
    io.AddInputCharacter('A');  frame();
    assert(!sinkEnteredDuringRender);
    assert(writeCalls == 2);
    assert(lastAddress == static_cast<uint16_t>(edited + 1) && lastValue == 0x0A);
    assert(memory.data()[edited] == 0x7F && memory.data()[static_cast<uint16_t>(edited + 1)] == 0x0A);

    // A host may deliver several characters before the next UI frame.
    for (char c : {'1', '2', 'B', 'c'}) io.AddInputCharacter(c);
    frame();
    assert(!sinkEnteredDuringRender && writeCalls == 4);
    assert(memory.data()[static_cast<uint16_t>(edited + 2)] == 0x12);
    assert(memory.data()[static_cast<uint16_t>(edited + 3)] == 0xBC);

    // Refused undo must not change another bank or consume the record.
    memory.setIIEMode(true);
    memory.memWrite(0xC005, 0);
    ImGui::ActivateItemByID(undoId);
    frame();
    assert(writeCalls == 4);
    memory.memWrite(0xC004, 0);
    ImGui::ActivateItemByID(undoId);
    frame();
    assert(writeCalls == 5 && lastAddress == edited + 3);
    ImGui::ActivateItemByID(redoId);
    frame();
    assert(writeCalls == 6 && lastAddress == edited + 3 && lastValue == 0xBC);
    memory.setIIEMode(false);

    // A flush with nothing staged is a no-op, not a replay.
    const int writes = writeCalls;
    viewer.flushPendingWrites();
    assert(writeCalls == writes);

    // The I/O page is never written, whatever is staged.
    assert(!pom2::memview::editable(pom2::DebugBank{}, 0xC030));

    const auto chord = [&](ImGuiKey modifier, ImGuiKey key) {
        io.AddKeyEvent(modifier, true);
        io.AddKeyEvent(key, true);
        frame();
        io.AddKeyEvent(key, false);
        io.AddKeyEvent(modifier, false);
        frame();
    };
    const ImGuiKey shortcut = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
    chord(shortcut, ImGuiKey_G);
    assert(gotoFocused && "the Go shortcut focuses the address field");
    io.AddInputCharactersUTF8("main:$0400");
    frame();
    io.AddKeyEvent(ImGuiKey_Enter, true); frame();
    io.AddKeyEvent(ImGuiKey_Enter, false); frame();
    assert(viewer.source().kind == pom2::DebugBank::Main && viewer.getViewportRange().startAddress == 0x0400);
    chord(ImGuiMod_Alt, ImGuiKey_LeftArrow);
    assert(viewer.source().kind == pom2::DebugBank::Any && "Back restores the old view's bank");
    chord(ImGuiMod_Alt, ImGuiKey_RightArrow);
    assert(viewer.source().kind == pom2::DebugBank::Main && "Forward restores the destination bank");

    width = 240.0f;
    frame(); frame();
    assert(horizontalScroll && "the full row stays accessible in a narrow window");
    chord(shortcut, ImGuiKey_F);
    assert(findOpen && "the Find shortcut opens the search popup");
    memory.memWrite(0x0400, 0xA7);
    memory.memWrite(0x0401, 0xC5);
    frame();
    io.AddInputCharactersUTF8("A7 C5"); frame();
    io.AddKeyEvent(ImGuiKey_Enter, true); frame();
    io.AddKeyEvent(ImGuiKey_Enter, false); frame();
    assert(viewer.cursor(at) && at == 0x0401 && "Find selects the two-byte match starting at the cursor");
    assert(writeCalls == 6 && "typing into Find never edits memory");

    viewer.setMode(pom2::memview::Mode::Code);
    assert(viewer.source().kind == pom2::DebugBank::Main && "Code keeps the bank chosen");
    viewer.setMode(pom2::memview::Mode::Hex);
    assert(viewer.source().kind == pom2::DebugBank::Main && "and so does Hex");

    ImGui::ClosePopupToLevel(0, true);
    frame();
    assert(!findOpen);
    ImGuiWindow* window = ImGui::FindWindowByName("Memory viewer");
    assert(window);
    ImGui::ActivateItemByID(window->GetID("Compare###compareRef"));
    frame();
    assert(GImGui->OpenPopupStack.Size == 1 && GImGui->OpenPopupStack.back().Window);
    ImGui::ActivateItemByID(GImGui->OpenPopupStack.back().Window->GetID("Capture bank"));
    frame();
    assert(GImGui->OpenPopupStack.empty());

    viewer.notShown();
    memory.memWrite(0x0410, 0x15);
    memory.memWrite(0x0430, 0x35);
    frame();
    ImGui::ActivateItemByID(window->GetID(ICON_FA_ANGLE_RIGHT "##nextChange"));
    frame();
    assert(viewer.cursor(at) && at == 0x0410 && "next change uses the reference kept while hidden");
    ImGui::ActivateItemByID(window->GetID(ICON_FA_ANGLE_LEFT "##prevChange"));
    frame();
    assert(viewer.cursor(at) && at == 0x0430 && "previous change wraps to the last difference");
    assert(writeCalls == 6 && "comparison and navigation do not write to memory");

    // A caller and its callee in two Code windows. Click the actual listing
    // row at the position where its symbol is rendered.
    constexpr uint16_t caller = 0x2300, callee = 0x2400;
    for (int i = -16; i <= 16; ++i) {
        memory.memWrite(caller + i, 0xEA);
        memory.memWrite(callee + i, 0xEA);
    }
    memory.memWrite(caller, 0x20); // JSR $2400
    memory.memWrite(caller + 1, 0x00);
    memory.memWrite(caller + 2, 0x24);
    ImVec2 callPos;
    context.label = [&](uint16_t addr, pom2::DebugBank) -> std::string {
        if (addr != caller) return {};
        callPos = ImGui::GetCursorScreenPos();
        callPos.x += 10.0f;
        callPos.y += ImGui::GetTextLineHeight() / 2;
        return "caller_with_a_long_label_in_a_narrow_docked_tab";
    };
    width = 420.0f;
    viewer.setMode(pom2::memview::Mode::Code);
    viewer.navigateToAddress(caller);
    frame(); frame();
    assert(horizontalScroll && "the full disassembly line is available in a narrow Code tab");
    auto doubleClickCall = [&] {
        io.AddMousePosEvent(callPos.x, callPos.y);
        frame();
        for (int n = 0; n < 2; ++n) {
            io.AddMouseButtonEvent(0, true); frame();
            io.AddMouseButtonEvent(0, false); frame();
        }
    };
    doubleClickCall();
    assert(viewer.settings().addr == callee && "double-click follows the JSR operand");
    chord(ImGuiMod_Alt, ImGuiKey_LeftArrow);
    assert(viewer.settings().addr == caller);
    for (int i = 0; i < 25; ++i) frame();
    io.AddKeyEvent(ImGuiMod_Shift, true);
    doubleClickCall();
    io.AddKeyEvent(ImGuiMod_Shift, false); frame();
    MemoryViewer_ImGui::Request req;
    assert(viewer.takeRequest(req) && req.kind == MemoryViewer_ImGui::Request::Kind::NewViewer);
    assert(req.addr == callee && viewer.settings().addr == caller);
    otherViewer.setSettings(viewer.settings());
    otherViewer.navigateToAddress(req.addr);
    otherOpen = true;
    frame(); frame();
    io.AddMousePosEvent(690.0f, kWinH * 0.5f); frame();
    io.AddMouseWheelEvent(0.0f, -1.0f); frame();
    assert(otherViewer.settings().addr == callee + 3 && viewer.settings().addr == caller);
    assert(!viewer.takeRequest(req) && writeCalls == 6);
    // New bytes and the wheel arrive in the same frame, before layout.
    memory.memWrite(callee + 3, 0x85);
    memory.memWrite(callee + 4, 0x59);
    io.AddMouseWheelEvent(0.0f, -1.0f); frame();
    assert(otherViewer.settings().addr == callee + 7 && "three instructions after STA patch");

    // Code in a bank the CPU does not see: the aux bank's bytes, named aux0,
    // over the CPU's view (Grouik, 2026-12-31).
    otherOpen = false;
    memory.setIIEMode(true);
    memory.memWrite(0xC005, 0);                       // RAMWRT: stores go to aux
    memory.memWrite(0x3100, 0x4C);                    // JMP $3200 there...
    memory.memWrite(0x3101, 0x00);
    memory.memWrite(0x3102, 0x32);
    memory.memWrite(0xC004, 0);
    memory.memWrite(0x3100, 0x60);                    // ...RTS in main
    std::string lineBank;
    context.label = [&](uint16_t addr, pom2::DebugBank bank) -> std::string {
        if (addr == 0x3100) lineBank = bank.text();
        return {};
    };
    context.resolve = [](std::string_view, pom2::DebugAddress& to) {
        to = {0x3100, {pom2::DebugBank::Aux, 0}};
        return true;
    };
    width = kWinW;
    frame();
    ImGui::SetWindowFocus("Memory viewer");           // the second viewer had it
    frame();
    chord(shortcut, ImGuiKey_G);
    assert(gotoFocused);
    io.AddInputCharactersUTF8("aux0:$3100"); frame();
    io.AddKeyEvent(ImGuiKey_Enter, true); frame();
    io.AddKeyEvent(ImGuiKey_Enter, false); frame(); frame();
    assert(viewer.wantsCode() && viewer.source().text() == "aux0" && lineBank == "aux0");
    ImGui::SetWindowFocus("Memory viewer");
    frame();
    ImGui::ClearActiveID();
    io.AddKeyEvent(ImGuiKey_RightArrow, true); frame();
    io.AddKeyEvent(ImGuiKey_RightArrow, false); frame();
    assert(viewer.settings().addr == 0x3200 && "the aux bank's JMP is followed, not main's RTS");
    // LC1 from a RAM address shows $D000, and Main comes back to where it was.
    const auto pick = [&](const char* button) {
        ImGui::ActivateItemByID(ImGui::FindWindowByName("Memory viewer")->GetID(button));
        frame(); frame();
    };
    // The boxes combine as the switches do (Grouik, 2026-12-31), the view
    // staying where it is as long as the mix has bytes there.
    const auto shows = [&](const char* text, uint16_t addr) {
        return pom2::memview::sourceText(viewer.source()) == text && viewer.settings().addr == addr;
    };
    pick("LC1");
    assert(shows("aux0+lc1+altzp", 0x3200) && "aux0 alone is ALTZP ticked: its own page zero");
    pick("ALTZP");
    assert(shows("aux0+lc1", 0x3200));
    pick("Aux");                                      // clears it: the card alone
    assert(shows("lc1", 0xD000));
    pick("ALTZP");
    assert(shows("aux0lc1", 0xD000));
    pick("ALTZP"); pick("LC1");
    assert(viewer.source().kind == pom2::DebugBank::Any && "nothing ticked: the CPU view");
    pick("Main");
    assert(shows("main", 0x3200) && "back where it was in the RAM");
    pick("CPU");
    assert(viewer.source().kind == pom2::DebugBank::Any);
    // A bank picked after a scroll keeps the view, not the cursor left behind;
    // the button already lit does nothing.
    const auto wheel = [&](float notches) {
        io.AddMousePosEvent(kWinW * 0.5f, kWinH * 0.6f); frame();
        io.AddMouseWheelEvent(0.0f, notches); frame();
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX); frame();
    };
    for (const auto mode : {pom2::memview::Mode::Code, pom2::memview::Mode::Hex}) {
        viewer.setMode(mode);
        viewer.navigateToAddress(0x3800); frame();
        for (int i = 0; i < 20; ++i) wheel(-5.0f);
        const uint16_t scrolled = viewer.settings().addr;
        assert(scrolled > 0x3820);
        for (const char* button : {"Main", "Main", "Aux", "CPU"}) {
            pick(button);
            assert(viewer.settings().addr == scrolled && "another bank, the same view");
        }
    }
    viewer.setMode(pom2::memview::Mode::Code);
    // The places are remembered however they were reached.
    viewer.navigateToAddress(0x3900); frame();
    viewer.navigateToAddress(0xD123); frame();
    pick("Main");
    assert(viewer.settings().addr == 0x3900);
    pick("LC2");
    assert(shows("main+lc2", 0x3900));
    pick("Main");
    assert(shows("lc2", 0xD123));
    // Another window's "Show in the Memory Viewer" means what the CPU sees,
    // unless it names the bank.
    pick("Aux");
    viewer.show({0x0300, {}}); frame();
    assert(viewer.source().kind == pom2::DebugBank::Any && viewer.settings().addr == 0x0300);
    viewer.show({0x0300, {pom2::DebugBank::Aux, 0}}); frame();
    assert(viewer.source().text() == "aux0");
    // Tab, the PC running in another bank: the lines are that bank's at once,
    // the ones a fresh viewer draws.
    for (int i = 0; i < 0x200; ++i) {
        memory.memWrite(0xC005, 0); memory.memWrite(0x3A00 + i, static_cast<uint8_t>(i * 73 + 11));
        memory.memWrite(0xC004, 0); memory.memWrite(0x3A00 + i, static_cast<uint8_t>(i * 151 + (i >> 3) * 29 + 7));
    }
    context.label = nullptr;
    const auto drawn = [&] { frame(); return viewer.getViewportRange(); };
    for (uint16_t pc = 0x3A40; pc < 0x3AC0; ++pc) {
        copy.pc = pc;
        viewer.show({0x3A20, {pom2::DebugBank::Aux, 0}}); frame(); frame();
        ImGui::SetWindowFocus("Memory viewer"); ImGui::ClearActiveID(); frame();
        io.AddKeyEvent(ImGuiKey_Tab, true); frame();
        io.AddKeyEvent(ImGuiKey_Tab, false);
        const auto tabbed = drawn();
        assert(viewer.source().kind == pom2::DebugBank::Any && viewer.settings().addr == pc);
        MemoryViewer_ImGui other;
        pom2::memview::ViewerSettings at3 = viewer.settings();
        other.setSettings(at3);
        std::swap(viewer, other);
        frame();
        const auto expected = drawn();
        std::swap(viewer, other);
        assert(tabbed.startAddress == expected.startAddress && tabbed.endAddress == expected.endAddress);
    }
    // A bank the machine has not: the CPU view, in name too.
    viewer.show({0x3A20, {pom2::DebugBank::Aux, 5}}); frame();
    assert(viewer.source().kind == pom2::DebugBank::Any);
    pick("Aux");
    assert(pom2::memview::sourceText(viewer.source()) == "aux0+mainzp" && "the box takes a bank that exists");
    // Each region's bytes, and its line, come from the bank the mix gives it.
    memory.memWrite(0xC009, 0);                       // ALTZP: the aux page zero
    memory.memWrite(0x0080, 0xA1);
    memory.memWrite(0xC008, 0);
    memory.memWrite(0x0080, 0xB2);
    const auto byteAt = [&](uint16_t a) { return copy.bytesFor(viewer.source(), nullptr)[a]; };
    const auto bankAt = [&](uint16_t a) { return pom2::memview::sourceBankAt(viewer.source(), a).text(); };
    // The four $D000 cells: bank 1 / 2 ($C08B / $C083, read twice), main / aux.
    for (const bool aux : {false, true}) {
        memory.memWrite(aux ? 0xC009 : 0xC008, 0);
        for (const uint16_t bank : {0xC08B, 0xC083}) {
            (void)memory.memRead(bank); (void)memory.memRead(bank);
            memory.memWrite(0xD000, static_cast<uint8_t>((aux ? 0xE0 : 0x40) + (bank == 0xC08B ? 1 : 2)));
        }
    }
    memory.memWrite(0xC008, 0);
    (void)memory.memRead(0xC082);                     // the ROM again, card protected
    memory.memWrite(0xC005, 0); memory.memWrite(0x3D00, 0xC3);
    memory.memWrite(0xC004, 0); memory.memWrite(0x3D00, 0xD4);
    frame();
    assert(byteAt(0x0080) == 0xB2 && bankAt(0x0080) == "main" && byteAt(0x3D00) == 0xC3 && bankAt(0x3D00) == "aux0");
    pick("LC1");
    assert(byteAt(0xD000) == 0x41);
    pick("LC2");
    assert(byteAt(0xD000) == 0x42);
    pick("ALTZP");
    assert(byteAt(0xD000) == 0xE2);
    pick("LC1");
    assert(byteAt(0xD000) == 0xE1);
    assert(byteAt(0x0080) == 0xA1 && bankAt(0x0080) == "aux0" && bankAt(0xD000) == "aux0lc1" && bankAt(0xF000) == "aux0lc0");
    pick("Main");
    assert(byteAt(0x0080) == 0xA1 && byteAt(0x3D00) == 0xD4 && bankAt(0x3D00) == "main" && bankAt(0xD000) == "aux0lc1");
    pick("CPU");
    // Following the PC goes on through a change of bank, and a bank that goes
    // away moves nothing.
    copy.pc = 0x3A40;
    {
        pom2::memview::ViewerSettings follow;
        follow.follow = pom2::memview::Follow::Pc;
        follow.mode = pom2::memview::Mode::Code;
        MemoryViewer_ImGui other;
        other.setSettings(follow);
        std::swap(viewer, other);
        frame(); pick("Aux");
        assert(shows("aux0+mainzp", 0x3A40));
        copy.pc = 0x3A60; frame();
        assert(viewer.settings().addr == 0x3A60 && "still following");
        std::swap(viewer, other);
    }
    for (const auto mode : {pom2::memview::Mode::Code, pom2::memview::Mode::Hex}) {
        viewer.setMode(mode);
        viewer.show({0x3800, {pom2::DebugBank::Aux, 0}}); frame();
        wheel(-2.0f);
        const uint16_t was = viewer.settings().addr;
        memory.setIIEMode(false); frame();
        assert(viewer.source().kind == pom2::DebugBank::Any && viewer.settings().addr == was);
        memory.setIIEMode(true);
    }
    // Hex rows wrap at $FFFF: a cursor on $0010 under them is on screen.
    {
        pom2::memview::ViewerSettings top;
        top.addr = 0xFF80;
        top.width = 16;
        MemoryViewer_ImGui other;
        other.setSettings(top);
        std::swap(viewer, other);
        frame();
        viewer.navigateToAddress(0x0010); frame();
        for (int i = 0; i < 2; ++i) wheel(1.0f);
        const uint16_t wrapped = viewer.settings().addr;
        assert(wrapped > 0xFF00);
        pick("Main");
        assert(viewer.settings().addr == wrapped && "Main holds the byte under the cursor");
        std::swap(viewer, other);
    }
    memory.setIIEMode(false);

    // The debugger uses the same listing but centres the PC and draws
    // individual syntax spans. Exercise real draw commands at both widths.
    std::vector<uint8_t> program(65536, 0xea);
    std::vector<pom2::DebugBank> banks(65536);
    program[caller] = 0xb5; // LDA $42,X
    program[caller+1] = 0x42;
    program[caller+2] = 0xa9; // LDA #$42
    program[caller+3] = 0x42;
    banks[caller].kind = pom2::DebugBank::Main;
    std::vector<pom2::DebugAddress> stops{{caller,{}}, {caller,banks[caller]}};
    pom2::ListingFrame listing;
    listing.debugger = true;
    listing.memory = program.data();
    listing.banks = banks.data();
    listing.breakpoints = &stops;
    listing.pc = caller;
    pom2::ListingCursor cursor;
    cursor.cursorValid = true;
    cursor.viewAddr = cursor.cursorAddr = caller;
    const pom2::ListingLabel labels = [](uint16_t address, pom2::DebugBank) {
        return std::string(address == 0x42 ? "pointer" : "");
    };
    assert(pom2::listingOperandNote(listing, labels, false, caller, 2) == "pointer");
    assert(pom2::listingOperandNote(listing, labels, false, caller+2, 2).empty());
    for (float panelWidth : {285.f, 820.f}) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({panelWidth, 400});
        ImGui::Begin("Listing");
        bool lookedUp = false;
        pom2::ListingHooks hooks;
        hooks.disabled = [&](pom2::DebugAddress bp) {
            lookedUp = bp.addr == caller;
            return bp.bank.kind == pom2::DebugBank::Any || panelWidth < 300;
        };
        pom2::drawListing(listing, cursor, labels, false, hooks);
        assert(lookedUp && cursor.listed[cursor.listed.size()/2] == caller);
        bool literal = false, number = false, indexReg = false, red = false;
        for (const auto& v : ImGui::GetWindowDrawList()->VtxBuffer) {
            red |= v.col == IM_COL32(245,76,80,255);
            literal |= v.col == IM_COL32(255,180,101,255);
            number |= v.col == IM_COL32(101,214,232,255);
            indexReg |= v.col == IM_COL32(203,160,250,255);
        }
        assert(literal && number && indexReg);
        assert(red == (panelWidth >= 300)); // disabled wildcard must not hide active main
        ImGui::End();
        ImGui::Render();
    }
    // "Disassemble from here", by the mouse: a Go to on an operand draws the
    // byte above it as data, and that line's menu makes it one instruction.
    // The word outlives a Go to elsewhere, in its own bank only, and only
    // while the opcode is the one it was given for.
    program[0x3500] = 0x85;                           // STA $58 / INY
    program[0x3501] = 0x58;
    program[0x3502] = 0xC8;
    listing.debugger = false;
    pom2::ListingCursor here;
    std::vector<uint16_t> known;
    const pom2::DisasmEvidence evidence = [&](uint16_t a) {
        return std::find(known.begin(), known.end(), a) != known.end() ? pom2::StartEvidence::Known
                                                                       : pom2::StartEvidence::None;
    };
    listing.evidence = &evidence;
    ImVec2 dataLine, menuItem;
    bool popupOpen = false;
    const pom2::ListingLabel locate = [&](uint16_t address, pom2::DebugBank) {
        if (address == 0x3500)
            dataLine = {ImGui::GetCursorScreenPos().x + 10.0f,
                        ImGui::GetCursorScreenPos().y + ImGui::GetTextLineHeight() / 2};
        return std::string();
    };
    pom2::ListingHooks menuHooks;
    menuHooks.lineMenu = [&](uint16_t, int, const std::string&, bool, bool) {
        popupOpen = true;                             // the first item is above these
        menuItem = {ImGui::GetWindowPos().x + 20.0f,
                    ImGui::GetWindowPos().y + ImGui::GetStyle().WindowPadding.y + ImGui::GetTextLineHeight() / 2};
        ImGui::MenuItem("another item");
    };
    std::vector<uint16_t> alsoKnown;                  // a breakpoint, an old run
    int pcNow = -1;
    const auto draw = [&] {
        known = alsoKnown;
        here.stated.applyTo({program.data(), listing.isa, nullptr}, banks.data(), pcNow, known);
        popupOpen = false;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({820, 400});
        ImGui::Begin("Listing menu");
        pom2::drawListing(listing, here, locate, false, menuHooks);
        ImGui::End();
        ImGui::Render();
    };
    const auto lists = [&](uint16_t a) {
        return std::find(here.listed.begin(), here.listed.end(), a) != here.listed.end();
    };
    here.viewAddr = 0x3501;
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    draw(); draw();
    assert(lists(0x3500) && lists(0x3501));
    io.AddMousePosEvent(dataLine.x, dataLine.y); draw();
    io.AddMouseButtonEvent(1, true); draw();
    io.AddMouseButtonEvent(1, false); draw(); draw();
    assert(popupOpen && "a right click opens the line's menu");
    io.AddMousePosEvent(menuItem.x, menuItem.y); draw();
    io.AddMouseButtonEvent(0, true); draw();
    io.AddMouseButtonEvent(0, false); draw(); draw();
    assert(!popupOpen && here.viewAddr == 0x3500 && lists(0x3500) && !lists(0x3501) && lists(0x3502));
    here.viewAddr = 0x6000; draw();
    assert(known == std::vector<uint16_t>{0x3500});
    here.viewAddr = 0x3502; draw();
    assert(lists(0x3500) && !lists(0x3501) && "still one instruction after a Go to elsewhere");
    banks[0x3500].kind = pom2::DebugBank::Aux; draw();
    assert(known.empty() && "it says nothing of another bank");
    banks[0x3500] = {}; draw();
    assert(known.size() == 1);
    program[0x3500] = 0xEA; draw();
    assert(known.empty() && "nor of another opcode");
    program[0x3500] = 0x85;
    // A later word that overlaps it wins.
    const pom2::DisasmView hereView{program.data(), listing.isa, &evidence};
    here.disassembleAt(hereView, banks.data(), 0x3501); draw();
    assert(known == std::vector<uint16_t>{0x3501});
    // Code, the stated RTS, a table: the guess going up gets this one wrong,
    // the user's word does not. A breakpoint inside gives way; the PC does not.
    program[0x3600] = 0x60;
    program[0x3601] = program[0x3602] = 0x02;
    for (int i = 0x3603; i < 0x3640; ++i) program[i] = 0x00;
    here.viewAddr = 0x3602; draw();
    assert(!lists(0x3600) && "the guess alone loses it");
    here.disassembleAt(hereView, banks.data(), 0x3600);
    here.viewAddr = 0x6000; draw();
    here.viewAddr = 0x3602; draw(); draw();
    assert(lists(0x3600) && "the stated start outlives a Go to elsewhere");
    program[0x3700] = 0xAD; program[0x3701] = 0xA9; program[0x3702] = 0x00;
    alsoKnown = {0x3700};
    here.disassembleAt(hereView, banks.data(), 0x3701);
    here.viewAddr = 0x6000; draw();
    here.viewAddr = 0x3704; draw(); draw();
    assert(lists(0x3701) && "a stated start wins over a breakpoint around it");
    pcNow = 0x3700; draw();
    assert(std::find(known.begin(), known.end(), 0x3701) == known.end() && "the PC wins over it");
    pcNow = -1;
    alsoKnown.clear();
    // Stated in one bank, then across its edge in another: the later word.
    program[0x3800] = 0x20;                           // JSR, three bytes
    here.disassembleAt(hereView, banks.data(), 0x3800);
    banks[0x3800].kind = pom2::DebugBank::Aux;
    here.disassembleAt(hereView, banks.data(), 0x3802);
    banks[0x3800] = {}; draw();
    assert(std::count(known.begin(), known.end(), 0x3802) == 1 && std::count(known.begin(), known.end(), 0x3800) == 0);
    ImGui::DestroyContext();
    std::printf("memory_viewer_write_lock_test: OK (%d writes applied)\n", writeCalls);
    return 0;
}

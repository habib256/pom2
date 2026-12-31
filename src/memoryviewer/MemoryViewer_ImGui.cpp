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

// MemoryViewer_ImGui — see the header for the design and the locking rule.

#include "MemoryViewer_ImGui.h"

#include "AppleIoNames.h"
#include "DisasmNavigation.h"
#include "IconsFontAwesome6.h"
#include "TextScreenCapture.h"

#include "ToolFont.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace mv = pom2::memview;
using pom2::DebugAddress;
using pom2::DebugAddressAction;
using pom2::DebugBank;

// ── The frame ───────────────────────────────────────────────────────────

const uint8_t* MemoryViewerFrame::bytesFor(const DebugBank& source, const uint8_t** known) const
{
    if (known) *known = nullptr;
    if (source.kind == DebugBank::Any) return cpu.size() == 0x10000 ? cpu.data() : nullptr;
    for (const Physical& p : physical)
        if (p.source == source) {
            if (known) *known = p.known.data();
            return p.bytes.data();
        }
    return nullptr;
}

// ── Small helpers ───────────────────────────────────────────────────────

namespace {

const char* regionName(int a)
{
    if (a < 0x0100)  return "Zero page";
    if (a < 0x0200)  return "Stack";
    if (a < 0x0400)  return "User RAM (low)";
    if (a < 0x0800)  return "Text page 1";
    if (a < 0x0C00)  return "Text page 2";
    if (a < 0x2000)  return "User RAM";
    if (a < 0x4000)  return "HGR page 1";
    if (a < 0x6000)  return "HGR page 2";
    if (a < 0xC000)  return "User RAM (high)";
    if (a < 0xC100)  return "Soft switches / I/O";
    if (a < 0xC800)  return "Slot ROMs";
    if (a < 0xD000)  return "Expansion ROM";
    if (a < 0xF800)  return "Applesoft ROM / language card";
    return                  "Monitor ROM + vectors / language card";
}

/// Stay on the row while an item `width` wide fits, else start a new one.
void sameLineOrWrap(float width)
{
    ImGui::SameLine();
    if (ImGui::GetCursorPosX() + width > ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x)
        ImGui::NewLine();
}

float buttonWidth(const char* label)
{
    return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
}

bool isIoPage(const DebugBank& source, uint16_t a)
{
    return source.kind == DebugBank::Any && a >= 0xC000 && a <= 0xC0FF;
}

int hexDigit(ImWchar c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool parseHexByte(const char* text, uint8_t& out)
{
    unsigned value = 0;
    const char* end = text + std::strlen(text);
    const auto parsed = std::from_chars(text, end, value, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != end || value > 0xFF) return false;
    out = static_cast<uint8_t>(value);
    return true;
}

} // namespace

// ── The viewer ──────────────────────────────────────────────────────────

void MemoryViewer_ImGui::setSettings(const mv::ViewerSettings& s)
{
    set_ = s;
    if (!mv::validSource(set_.source)) set_.source = DebugBank{};
    if (set_.width != 0) set_.width = mv::sanitizeRowWidth(set_.width);
    history_.clear();
    sel_ = {};
    editAddr_ = -1;
    searchMatched_ = false;
    status_.clear();
    comparison_.clear();
    undo_.clear();
    redo_.clear();
    top_ = mv::alignRow(set_.addr, set_.width ? set_.width : 16);
    listing_ = {};
    listing_.viewAddr = set_.addr;
    lowPlace_ = 0x0000;
    highPlace_ = 0xD000;
    auxIndex_ = 0;
    noteAuxIndex();
}

void MemoryViewer_ImGui::noteAuxIndex()
{
    if (mv::usesAux(set_.source)) auxIndex_ = set_.source.index;
}

// What the user is looking at: the cursor when it is on screen, else the view
// (a scroll and "follow" move the view and leave the cursor behind).
uint16_t MemoryViewer_ImGui::shown() const
{
    const uint16_t cursor = here();
    if (wantsCode())
        return std::find(listing_.listed.begin(), listing_.listed.end(), cursor) != listing_.listed.end()
            ? cursor : listing_.viewAddr;
    return static_cast<uint16_t>(cursor - top_) < rowsShown_ * bprShown_ ? cursor : top_;   // rows wrap at $FFFF
}

uint16_t MemoryViewer_ImGui::here() const
{
    if (wantsCode()) return listing_.cursorValid ? listing_.cursorAddr : listing_.viewAddr;
    return sel_.active ? sel_.end : top_;
}

void MemoryViewer_ImGui::setMode(mv::Mode mode)
{
    if (set_.mode == mode) return;
    const uint16_t at = shown();
    set_.mode = mode;
    applyLocation({at, set_.source});
}

void MemoryViewer_ImGui::go(uint16_t addr)
{
    goTo({addr, set_.source});
}

void MemoryViewer_ImGui::goTo(DebugAddress location)
{
    const DebugAddress from{shown(), set_.source};
    if (location != from) history_.visit(from);
    applyLocation(location);
}

void MemoryViewer_ImGui::applyLocation(DebugAddress location)
{
    const uint16_t addr = location.addr;
    // Another bank: the lines walked in the old one mean nothing here.
    if (set_.source != location.bank) listing_.walk = {};
    set_.source = location.bank;
    noteAuxIndex();
    userMoved_ = true;
    editAddr_ = -1;
    searchMatched_ = false;
    status_.clear();
    listing_.goTo(addr);
    listing_.cursorAddr = addr;
    listing_.cursorBank = DebugBank{};
    listing_.cursorValid = true;
    listing_.lookingAround = true;
    top_ = mv::alignRow(addr, bprShown_);
    sel_ = {true, addr, addr};
    set_.addr = set_.mode == mv::Mode::Code ? addr : top_;
}

// The bytes shown change, nothing else: the view, the cursor's address and
// what is followed stay.
void MemoryViewer_ImGui::swapSource(DebugBank source)
{
    const uint16_t view = listing_.viewAddr, top = top_;
    const bool moved = userMoved_;
    applyLocation({shown(), source});
    listing_.viewAddr = view;
    top_ = top;
    set_.addr = wantsCode() ? view : top;
    userMoved_ = moved;
}

// Another bank, the view where it stands (and still following what it
// follows); at the last place seen in its half of the map when the bank has no
// byte there (LC1 picked from $0800 shows $D000).
void MemoryViewer_ImGui::chooseSource(DebugBank source)
{
    if (source == set_.source) return;
    uint16_t at = shown();
    if (mv::sourceCovers(source, at)) {
        const DebugAddress from{at, set_.source};
        swapSource(source);
        history_.visit(from);
        return;
    }
    at = mv::sourceFirst(source);
    const uint16_t place = at < 0xC000 ? lowPlace_ : highPlace_;
    if (mv::sourceCovers(source, place)) at = place;
    goTo({at, source});
}

// A place the machine names (the PC, the stack): in the CPU view when the
// bank chosen holds another byte there.
void MemoryViewer_ImGui::goToMachine(const MemoryViewerFrame& f, uint16_t addr)
{
    const DebugBank mapped = f.banks.size() == 0x10000 ? f.banks[addr] : f.pageBanks[addr >> 8];
    const bool covered = mv::sourceCovers(set_.source, addr);
    const bool same = set_.source.kind == DebugBank::Any ||
        (covered ? pom2::physicalCell({addr, mv::sourceBankAt(set_.source, addr)}) == pom2::physicalCell({addr, mapped})
                 : wantsCode());                       // Code reads the CPU view there
    goTo({addr, same ? set_.source : DebugBank{}});
}

void MemoryViewer_ImGui::back()
{
    DebugAddress to;
    if (history_.back({shown(), set_.source}, to)) applyLocation(to);
}

void MemoryViewer_ImGui::forward()
{
    DebugAddress to;
    if (history_.forward({shown(), set_.source}, to)) applyLocation(to);
}

void MemoryViewer_ImGui::navigateToAddress(int address)
{
    go(static_cast<uint16_t>(address & 0xFFFF));
}

void MemoryViewer_ImGui::show(DebugAddress location)
{
    goTo({location.addr, mv::sourceFor(location, set_.source)});
}

MemoryViewer_ImGui::ViewportRange MemoryViewer_ImGui::getViewportRange() const
{
    if (set_.mode == mv::Mode::Code && !listing_.listed.empty())
        return {listing_.listed.front(), listing_.listed.back()};
    const int span = bprShown_ * rowsShown_;
    return {top_, std::min(0xFFFF, top_ + span - 1)};
}

bool MemoryViewer_ImGui::takeRequest(Request& out)
{
    if (requests_.empty()) return false;
    out = requests_.front();
    requests_.erase(requests_.begin());
    return true;
}

void MemoryViewer_ImGui::requestNewViewer(uint16_t addr)
{
    status_.clear();
    Request r;
    r.kind = Request::Kind::NewViewer;
    r.addr = addr;
    requests_.push_back(r);
}

void MemoryViewer_ImGui::newViewerUnavailable()
{
    status_ = "All Memory Viewers are open. Close one to open another.";
}

void MemoryViewer_ImGui::address(DebugAddressAction action, uint16_t addr, DebugBank bank)
{
    if (action == DebugAddressAction::None) return;
    Request r;
    r.kind = Request::Kind::Address;
    r.action = action;
    r.addr = addr;
    r.bank = bank;
    requests_.push_back(r);
}

void MemoryViewer_ImGui::notShown()
{
    changes_.reset();
    dragging_ = false;
    editAddr_ = -1;
}

// ── One frame ───────────────────────────────────────────────────────────

void MemoryViewer_ImGui::render(const MemoryViewerFrame& f, const Context& ctx)
{
    if (!f.valid || f.cpu.size() < 0x10000) {
        ImGui::TextDisabled("memory not attached");
        return;
    }
    // A bank this machine has not (another profile, a smaller RamWorks, a card
    // taken out): the CPU view, rather than its name over other bytes.
    const DebugBank& s = set_.source;
    if ((mv::usesAux(s) && (!f.iie || s.index >= f.auxBanks)) || (s.kind == DebugBank::Slot && !f.slotHasCard[s.index]))
        swapSource({});
    if (auxIndex_ >= f.auxBanks) auxIndex_ = 0;
    // Following a register: a scroll suspends it until the machine next
    // stops or runs, as the Debugger's Follow PC.
    if (wasRunning_ != f.running) userMoved_ = false;
    wasRunning_ = f.running;
    uint16_t target = 0;
    if (!userMoved_ && mv::followTarget(set_.follow, f.pc, f.sp, set_.zp, f.cpu.data(), target)) {
        if (set_.mode == mv::Mode::Code) { if (listing_.viewAddr != target) listing_.goTo(target); }
        else top_ = mv::keepVisible(top_, rowsShown_, bprShown_, target);
    }

    drawToolbar(f, ctx);
    if (set_.mode == mv::Mode::Code) drawCode(f, ctx);
    else {
        // Use the bank selected by the toolbar in this frame.
        if (set_.source != trackedSource_) { changes_.reset(); trackedSource_ = set_.source; }
        if (comparison_.appliesTo(set_.source)) changes_.reset();
        else if (const uint8_t* bytes = f.bytesFor(set_.source, nullptr))
            changes_.observe(bytes, f.running, f.cycles);
        drawHex(f, ctx);
    }
    drawStatus(f);
    set_.addr = set_.mode == mv::Mode::Code ? listing_.viewAddr : top_;
    if (const uint16_t at = shown(); at < 0xC000) lowPlace_ = at;
    else if (at >= 0xD000) highPlace_ = at;
}

// ── The toolbar ─────────────────────────────────────────────────────────

void MemoryViewer_ImGui::drawToolbar(const MemoryViewerFrame& f, const Context& ctx)
{
    if (ImGui::Shortcut(ImGuiMod_Alt | ImGuiKey_LeftArrow)) back();
    if (ImGui::Shortcut(ImGuiMod_Alt | ImGuiKey_RightArrow)) forward();
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) {
        if (ImGui::IsMouseClicked(3)) back();
        if (ImGui::IsMouseClicked(4)) forward();
    }
    if (ImGui::RadioButton("Hex", !wantsCode())) setMode(mv::Mode::Hex);
    ImGui::SameLine();
    if (ImGui::RadioButton("Code", wantsCode())) setMode(mv::Mode::Code);
    const bool code = wantsCode();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The Debugger's listing, which stays where you put it:\n"
                          "Double-click, Right or Enter follows the operand.\n"
                          "Shift+double-click opens it in a new Code window.\n"
                          "Left goes back. Tab goes to the PC.");

    // The bank: what the CPU sees now, one physical bank, or several. The usual ones
    // are one click away (Grouik, 2026-12-31), the list has them all.
    {
        using Ram = mv::Switches::Ram;
        const mv::Switches now = mv::switchesOf(set_.source);
        const auto box = [&](const char* label, bool on, const char* tip) {
            sameLineOrWrap(ImGui::GetFrameHeight() + ImGui::CalcTextSize(label).x + 8.0f);
            const bool clicked = ImGui::Checkbox(label, &on);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tip);
            return clicked;
        };
        const auto ram = [&](Ram r) {                 // a second click clears it
            mv::Switches w = now;
            w.ram = now.ram == r ? Ram::None : r;
            chooseSource(mv::sourceOf(w, auxIndex_));
        };
        const auto card = [&](uint8_t bank) {
            mv::Switches w = now;
            w.lc = now.lc == bank ? uint8_t{0} : bank;
            chooseSource(mv::sourceOf(w, auxIndex_));
        };
        sameLineOrWrap(ImGui::GetFrameHeight() + ImGui::CalcTextSize("CPU").x + 8.0f);
        if (ImGui::RadioButton("CPU", set_.source.kind == DebugBank::Any)) chooseSource({});
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("What the CPU reads now, as the switches stand.\n"
                              "The boxes: what it would read with these ones.");
        if (box("Main", now.ram == Ram::Main, "Main RAM, $0200-$BFFF. Its page zero and stack: ALTZP off")) ram(Ram::Main);
        if (f.iie && box("Aux", now.ram == Ram::Aux, "Auxiliary RAM, $0200-$BFFF. Its page zero and stack: ALTZP"))
            ram(Ram::Aux);
        if (box("LC1", now.lc == 1, "Language card RAM, $D000 bank 1 and $E000-$FFFF")) card(1);
        if (box("LC2", now.lc == 2, "Language card RAM, $D000 bank 2 and $E000-$FFFF")) card(2);
        if (f.iie) {
            ImGui::BeginDisabled(now.ram == Ram::None && now.lc == 0);
            if (box("ALTZP", now.altzp, "The auxiliary page zero, stack and language card,\n"
                                        "instead of the main ones")) {
                mv::Switches w = now;
                w.altzp = !now.altzp;
                chooseSource(mv::sourceOf(w, auxIndex_));
            }
            ImGui::EndDisabled();
        }
    }
    const std::string current = mv::sourceLabel(set_.source);
    sameLineOrWrap(ImGui::GetFontSize() * 9.0f);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    if (ImGui::BeginCombo("##bank", current.c_str())) {
        std::vector<DebugBank> choices{DebugBank{}, DebugBank{DebugBank::Main}};
        if (f.iie)
            for (uint32_t i = 0; i < f.auxBanks && i < 128; ++i)
                choices.push_back(DebugBank{DebugBank::Aux, static_cast<uint8_t>(i)});
        choices.push_back(DebugBank{DebugBank::Language, 0, 1});
        choices.push_back(DebugBank{DebugBank::Language, 0, 2});
        if (f.iie)
            for (uint32_t i = 0; i < f.auxBanks && i < 128; ++i)
                for (uint8_t seg = 1; seg <= 2; ++seg)
                    choices.push_back(DebugBank{DebugBank::AuxLanguage, static_cast<uint8_t>(i), seg});
        choices.push_back(DebugBank{DebugBank::Rom, 0});
        for (int slot = 1; slot <= 7; ++slot)
            if (f.slotHasCard[static_cast<std::size_t>(slot)])
                choices.push_back(DebugBank{DebugBank::Slot, static_cast<uint8_t>(slot)});
        for (const DebugBank& b : choices) {
            const std::string label = mv::sourceLabel(b) + "##" + b.text();
            if (ImGui::Selectable(label.c_str(), b == set_.source)) chooseSource(b);
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("CPU view: what the CPU fetches at each address now (aux,\n"
                          "language card and ROM as the switches select them).\n"
                          "A physical bank: that memory, whatever is mapped; in\n"
                          "Code, over the CPU view. Bytes are typed over in the\n"
                          "CPU view only.");

    if (!code) {
        static const char* kWidths[] = {"fit", "8", "16", "32"};
        int w = set_.width == 8 ? 1 : set_.width == 16 ? 2 : set_.width == 32 ? 3 : 0;
        sameLineOrWrap(ImGui::GetFontSize() * 4.0f);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.0f);
        if (ImGui::Combo("##width", &w, kWidths, 4)) set_.width = w == 0 ? 0 : 8 << (w - 1);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bytes a row (fit: as many as the window holds).");
        sameLineOrWrap(ImGui::GetFrameHeight() + ImGui::CalcTextSize("Text").x + 8.0f);
        ImGui::Checkbox("Text", &set_.text);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The bytes as the Apple II's text screen shows them:\n"
                              "normal, inverse (boxed), flashing (dim box), MouseText (?).");
    }

    static const char* kFollow[] = {"no follow", "follow PC", "follow SP", "follow ($zp)"};
    int follow = static_cast<int>(set_.follow);
    sameLineOrWrap(ImGui::GetFontSize() * 6.5f);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.5f);
    if (ImGui::Combo("##follow", &follow, kFollow, 4)) {
        set_.follow = static_cast<mv::Follow>(follow);
        userMoved_ = false;
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Keep the view on the PC, the stack pointer or the\n"
                          "address a zero-page pointer holds. Scrolling away\n"
                          "suspends it until the machine next stops or runs.");
    if (set_.follow == mv::Follow::ZpPointer) {
        char zp[4];
        std::snprintf(zp, sizeof zp, "%02X", set_.zp);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 2.2f);
        if (ImGui::InputText("##zp", zp, sizeof zp, ImGuiInputTextFlags_CharsHexadecimal |
                                                    ImGuiInputTextFlags_CharsUppercase)) {
            uint8_t v = 0;
            if (parseHexByte(zp, v)) set_.zp = v;
        }
    }

    // Go to: an address, a label of the symbols, bank:$addr.
    const float fieldW = ImGui::GetFontSize() * 8.0f;
    sameLineOrWrap(fieldW + buttonWidth("Go") + ImGui::GetStyle().ItemSpacing.x);
    ImGui::SetNextItemWidth(fieldW);
    // ImGui maps the macOS Command key to its Ctrl modifier at input time.
    constexpr ImGuiKeyChord shortcutMod = ImGuiMod_Ctrl;
    const char* shortcutName = ImGui::GetIO().ConfigMacOSXBehaviors ? "Cmd" : "Ctrl";
    if (ImGui::Shortcut(shortcutMod | ImGuiKey_G)) ImGui::SetKeyboardFocusHere();
    const bool entered = ImGui::InputTextWithHint("##goto", "$C600 or label", gotoBuf_, sizeof gotoBuf_,
                                                  ImGuiInputTextFlags_EnterReturnsTrue);
    if (ImGui::IsItemHovered() && !ImGui::IsItemActive())
        ImGui::SetTooltip("Go to (%s+G): hex address, symbol, or bank:$addr", shortcutName);
    ImGui::SameLine();
    if ((ImGui::Button("Go") || entered) && gotoBuf_[0]) {
        DebugAddress at;
        // A cell no access reaches (main:$D000) is refused, as in the Debugger.
        gotoFailed_ = !(ctx.resolve && ctx.resolve(gotoBuf_, at)) ||
                      (at.bank.kind != DebugBank::Any && !pom2::namesCell(at));
        if (!gotoFailed_) {
            if (at.bank.kind == DebugBank::Any) go(at.addr);
            else show(at);
        }
    }
    sameLineOrWrap(buttonWidth(ICON_FA_ARROW_LEFT) + buttonWidth(ICON_FA_ARROW_RIGHT) +
                   ImGui::GetStyle().ItemSpacing.x);
    ImGui::BeginDisabled(!history_.canBack());
    if (ImGui::Button(ICON_FA_ARROW_LEFT)) back();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Back (Alt+Left, the mouse's back button)");
    ImGui::SameLine();
    ImGui::BeginDisabled(!history_.canForward());
    if (ImGui::Button(ICON_FA_ARROW_RIGHT)) forward();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Forward (Alt+Right)");

    // Places, find, the edits' undo, another viewer.
    sameLineOrWrap(buttonWidth("Places") + buttonWidth(ICON_FA_MAGNIFYING_GLASS) + buttonWidth("+") +
                   3.0f * ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::Button("Places")) ImGui::OpenPopup("##places");
    if (ImGui::BeginPopup("##places")) {
        struct Place { const char* name; uint16_t at; };
        static const Place kPlaces[] = {
            {"Zero page  $0000", 0x0000}, {"Stack  $0100", 0x0100}, {"Text page 1  $0400", 0x0400},
            {"Text page 2  $0800", 0x0800}, {"Hi-res page 1  $2000", 0x2000},
            {"Hi-res page 2  $4000", 0x4000}, {"I/O  $C000", 0xC000}, {"Slot ROMs  $C100", 0xC100},
            {"Applesoft  $D000", 0xD000}, {"Monitor  $F800", 0xF800}, {"Vectors  $FFFA", 0xFFFA},
        };
        for (const Place& p : kPlaces)
            if (ImGui::MenuItem(p.name)) go(p.at);
        ImGui::Separator();
        char item[32];
        std::snprintf(item, sizeof item, "PC  $%04X", f.pc);
        if (ImGui::MenuItem(item)) goToMachine(f, f.pc);
        std::snprintf(item, sizeof item, "SP  $%04X", 0x0100 + f.sp);
        if (ImGui::MenuItem(item)) goToMachine(f, static_cast<uint16_t>(0x0100 + f.sp));
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    const bool findShortcut = ImGui::Shortcut(shortcutMod | ImGuiKey_F);
    if (ImGui::Button(ICON_FA_MAGNIFYING_GLASS) || findShortcut) ImGui::OpenPopup("##find");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Find bytes or Apple II text (%s+F)", shortcutName);
    if (ImGui::BeginPopup("##find")) {
        if (ImGui::Checkbox("Text", &searchText_)) { searchMatched_ = false; status_.clear(); }
        ImGui::SameLine();
        ImGui::TextDisabled(searchText_ ? "(letters; high bit set or not)" : "(hex bytes: A9 FF 48)");
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("##find", searchBuf_, sizeof searchBuf_,
                                            ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::IsItemEdited()) { searchMatched_ = false; status_.clear(); }
        if (ImGui::Button("Find next") || enter) search(f, false);
        ImGui::SameLine();
        if (ImGui::Button("Find previous")) search(f, true);
        if (!status_.empty()) ImGui::TextUnformatted(status_.c_str());
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("+")) requestNewViewer(shown());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open another Memory Viewer here");
    if (!undo_.empty() || !redo_.empty()) {
        ImGui::SameLine();
        ImGui::BeginDisabled(undo_.empty());
        if (ImGui::Button(ICON_FA_ROTATE_LEFT)) undo();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Undo the last byte typed");
        ImGui::SameLine();
        ImGui::BeginDisabled(redo_.empty());
        if (ImGui::Button(ICON_FA_ROTATE_RIGHT)) redo();
        ImGui::EndDisabled();
    }
    if (!code) drawComparison(f);
    if (gotoFailed_) ImGui::TextColored(ImVec4(0.85f, 0.30f, 0.25f, 1.0f), "unknown address or label, or no such cell in that bank");
}

void MemoryViewer_ImGui::drawComparison(const MemoryViewerFrame& f)
{
    const uint8_t* known = nullptr;
    const uint8_t* bytes = f.bytesFor(set_.source, &known);
    comparison_.refresh(bytes, known, set_.source);
    const bool comparing = bytes && comparison_.appliesTo(set_.source);
    char button[56] = "Compare###compareRef";
    if (comparing) std::snprintf(button, sizeof button, "Compare (%zu)###compareRef", comparison_.count());
    sameLineOrWrap(buttonWidth(button));
    if (ImGui::Button(button)) ImGui::OpenPopup("##compare");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Compare this bank or selection with a captured reference");
    if (ImGui::BeginPopup("##compare")) {
        if (comparison_.hasReference()) {
            const auto range = comparison_.range();
            ImGui::TextDisabled("%s  $%04X–$%04X", mv::sourceLabel(comparison_.source()).c_str(),
                                range.first(), range.last());
            ImGui::Separator();
        }
        if (ImGui::MenuItem("Capture bank", nullptr, false, bytes != nullptr))
            comparison_.capture(bytes, known, set_.source);
        if (ImGui::MenuItem("Capture selection", nullptr, false, bytes && sel_.active))
            comparison_.capture(bytes, known, set_.source, sel_);
        if (ImGui::MenuItem("Clear reference", nullptr, false, comparison_.hasReference()))
            comparison_.clear();
        ImGui::EndPopup();
    }
    if (!bytes || !comparison_.appliesTo(set_.source)) return;
    const char* previous = ICON_FA_ANGLE_LEFT "##prevChange";
    const char* next = ICON_FA_ANGLE_RIGHT "##nextChange";
    sameLineOrWrap(buttonWidth(previous) + buttonWidth(next) + ImGui::GetStyle().ItemSpacing.x);
    ImGui::BeginDisabled(comparison_.count() == 0);
    if (ImGui::Button(previous))
        if (const auto at = comparison_.next(here(), true)) go(*at);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Previous changed byte");
    ImGui::SameLine();
    if (ImGui::Button(next))
        if (const auto at = comparison_.next(here(), false)) go(*at);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Next changed byte");
    ImGui::EndDisabled();
}

// ── The hex view ────────────────────────────────────────────────────────

void MemoryViewer_ImGui::drawHex(const MemoryViewerFrame& f, const Context& ctx)
{
    const uint8_t* known = nullptr;
    const uint8_t* bytes = f.bytesFor(set_.source, &known);
    const float statusH = ImGui::GetTextLineHeightWithSpacing();
    const ImGuiWindowFlags scrollFlags = set_.width ? ImGuiWindowFlags_HorizontalScrollbar
                                                   : ImGuiWindowFlags_NoScrollbar;
    ImGui::BeginChild("##hex", ImVec2(0, std::max(4.0f * statusH, ImGui::GetContentRegionAvail().y - statusH)),
                      ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollWithMouse | scrollFlags);
    if (!set_.width && ImGui::GetScrollX() != 0.0f) ImGui::SetScrollX(0.0f);
    {
    pom2::ToolFont mono(ctx.mono);          // the font goes before EndChild
    if (!bytes) {
        ImGui::TextDisabled("reading...");      // the frame after a new bank is chosen
    } else {
    const ImGuiIO& io = ImGui::GetIO();
    const float lineH = ImGui::GetTextLineHeightWithSpacing();
    const float cw = ImGui::CalcTextSize("0").x;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const int rows = std::max(1, static_cast<int>(avail.y / lineH));

    // The address column: as wide as the widest bank name on screen.
    auto rowBank = [&](uint16_t rowAddr) {
        return set_.source.kind == DebugBank::Any ? f.pageBanks[rowAddr >> 8]
                                                  : mv::sourceBankAt(set_.source, rowAddr);
    };
    int bpr = set_.width ? set_.width : 16;
    int addrChars = 10;
    for (int pass = 0; pass < 2; ++pass) {   // the width depends on bpr, bpr (fit) on the width
        addrChars = 10;
        for (int r = 0; r < rows; ++r)
            addrChars = std::max<int>(addrChars,
                static_cast<int>(rowBank(mv::stepRows(top_, r, bpr)).text().size()) + 6);
        if (set_.width == 0)
            bpr = mv::fitBytesPerRow(static_cast<int>(avail.x / cw) - 1, addrChars, set_.text);
    }
    if (bpr != bprShown_) top_ = mv::alignRow(top_, bpr);
    top_ = mv::alignRow(top_, bpr);
    bprShown_ = bpr;
    rowsShown_ = rows;
    const int hexStart = addrChars + 2;
    const int groups = bpr > 8 ? bpr / 8 - 1 : 0;
    const int textStart = hexStart + bpr * 3 + groups + 1;

    // The wheel: a few rows a notch (Ctrl + wheel is the interface zoom).
    if (ImGui::IsWindowHovered() && io.MouseWheel != 0.0f && !io.KeyCtrl) {
        const int n = mv::wheelSteps(wheelAccum_, io.MouseWheel);
        if (n != 0) { top_ = mv::stepRows(top_, n, bpr); userMoved_ = true; }
    }

    // The mouse: one surface over the grid, hit-tested by arithmetic (no
    // item per byte: a 32-row grid of 32 bytes would be a thousand).
    auto cellAt = [&](ImVec2 p, uint16_t& at) {
        const int row = static_cast<int>(std::floor((p.y - origin.y) / lineH));
        const int ch  = static_cast<int>(std::floor((p.x - origin.x) / cw));
        if (row < 0 || row >= rows) return false;
        int col = -1;
        if (ch >= textStart && ch < textStart + bpr && set_.text) col = ch - textStart;
        for (int c = 0; c < bpr && col < 0; ++c) {
            const int s = hexStart + c * 3 + c / 8;
            if (ch >= s && ch < s + 3) col = c;
        }
        if (col < 0) return false;
        at = static_cast<uint16_t>(mv::stepRows(top_, row, bpr) + col);
        return true;
    };
    ImGui::SetNextItemAllowOverlap();
    const float columns = set_.width ? cw * mv::rowChars(bpr, addrChars, set_.text) : 0.0f;
    ImGui::InvisibleButton("##grid", ImVec2(std::max({1.0f, avail.x, columns}), rows * lineH),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    uint16_t at = 0;
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && cellAt(io.MousePos, at)) {
        // Follow the 16-bit word that starts here (low byte first).
        dragging_ = false;
        if (mv::readable(set_.source, known, at) &&
            mv::readable(set_.source, known, static_cast<uint16_t>(at + 1))) go(mv::wordAt(bytes, at));
    } else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && cellAt(io.MousePos, at)) {
        if (io.KeyShift && sel_.active) sel_.end = at;
        else sel_ = {true, at, at};
        dragging_ = true;
        editAddr_ = -1;
    }
    if (dragging_ && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        ImVec2 p = io.MousePos;
        // Past the top or the bottom: the grid scrolls a row a frame.
        if (p.y < origin.y)                  { top_ = mv::stepRows(top_, -1, bpr); p.y = origin.y; }
        else if (p.y >= origin.y + rows * lineH) { top_ = mv::stepRows(top_, 1, bpr); p.y = origin.y + (rows - 1) * lineH; }
        if (cellAt(p, at)) sel_.end = at;
    } else {
        dragging_ = false;
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && cellAt(io.MousePos, at)) {
        if (!sel_.contains(at)) sel_ = {true, at, at};
        popupAddr_ = at;
        ImGui::OpenPopup("##byte");
    }
    if (hovered && cellAt(io.MousePos, at)) {
        if (isIoPage(set_.source, at)) {
            const char* name = pom2::motherboardIoTip(at, f.iie, f.iicClass);
            ImGui::SetTooltip("$%04X%s%s\nNot read: reading a soft switch is an action\n"
                              "(it flips the switch), so the viewer never does.",
                              at, name ? "  " : "", name ? name : "");
        } else if (const auto previous = comparison_.previousValue(at)) {
            ImGui::SetTooltip("$%04X  $%02X → $%02X", at, *previous, bytes[at]);
        }
    }

    hexKeys();

    // ── Paint ────────────────────────────────────────────────────────────
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 textCol = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 dimCol  = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 selCol  = ImGui::GetColorU32(ImGuiCol_TextSelectedBg);
    const bool comparing = comparison_.appliesTo(set_.source);
    const ImU32 chgCol = comparing ? IM_COL32(45, 150, 220, 160) : IM_COL32(255, 120, 40, 150);
    ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
    bg.w = 1.0f;
    const ImU32 bgCol = ImGui::ColorConvertFloat4ToU32(bg);
    const float glyphH = ImGui::GetFontSize();
    for (int r = 0; r < rows; ++r) {
        const uint16_t rowAddr = mv::stepRows(top_, r, bpr);
        const float y = origin.y + r * lineH;
        char label[24];
        if (mv::sourceCovers(set_.source, rowAddr) || set_.source.kind == DebugBank::Any)
            std::snprintf(label, sizeof label, "%s:$%04X", rowBank(rowAddr).text().c_str(), rowAddr);
        else
            std::snprintf(label, sizeof label, "$%04X", rowAddr);
        dl->AddText(ImVec2(origin.x, y), dimCol, label);
        for (int c = 0; c < bpr; ++c) {
            const auto a = static_cast<uint16_t>(rowAddr + c);
            const bool covered = mv::readable(set_.source, known, a);
            const float x = origin.x + static_cast<float>(hexStart + c * 3 + c / 8) * cw;
            const bool selected = sel_.contains(a);
            if (selected) {
                // Joined across the blank to the next selected byte.
                const bool joins = c + 1 < bpr && sel_.contains(static_cast<uint16_t>(a + 1));
                dl->AddRectFilled(ImVec2(x - 1.0f, y), ImVec2(x + (joins ? 3.0f : 2.0f) * cw + 1.0f, y + glyphH),
                                  selCol);
            }
            if (covered && (comparing ? comparison_.previousValue(a).has_value() : changes_.changed(a)))
                dl->AddRectFilled(ImVec2(x - 1.0f, y), ImVec2(x + 2.0f * cw + 1.0f, y + glyphH), chgCol);
            const bool editing = static_cast<int>(a) == editAddr_;
            char hex[4];
            if (editing && editDigit_ >= 0) std::snprintf(hex, sizeof hex, "%X_", editDigit_);
            else if (editing)               std::snprintf(hex, sizeof hex, "__");
            else if (covered)               std::snprintf(hex, sizeof hex, "%02X", bytes[a]);
            else                            std::snprintf(hex, sizeof hex, "--");
            dl->AddText(ImVec2(x, y), covered ? textCol : dimCol, hex);
            if (sel_.active && a == sel_.end)
                dl->AddRect(ImVec2(x - 1.0f, y), ImVec2(x + 2.0f * cw + 1.0f, y + glyphH), textCol);
            if (!set_.text || !covered) continue;
            // The text column: the glyph the Apple II shows for this byte.
            const float tx = origin.x + static_cast<float>(textStart + c) * cw;
            const mv::TextStyle style = mv::appleTextStyle(bytes[a], f.altChar);
            const char glyph[2] = {pom2::textScreenChar(bytes[a], f.altChar), 0};
            if (selected) dl->AddRectFilled(ImVec2(tx, y), ImVec2(tx + cw, y + glyphH), selCol);
            switch (style) {
                case mv::TextStyle::Normal:
                    dl->AddText(ImVec2(tx, y), textCol, glyph);
                    break;
                case mv::TextStyle::Inverse:
                    dl->AddRectFilled(ImVec2(tx, y), ImVec2(tx + cw, y + glyphH), textCol);
                    dl->AddText(ImVec2(tx, y), bgCol, glyph);
                    break;
                case mv::TextStyle::Flash:
                    dl->AddRectFilled(ImVec2(tx, y), ImVec2(tx + cw, y + glyphH), dimCol);
                    dl->AddText(ImVec2(tx, y), bgCol, glyph);
                    break;
                case mv::TextStyle::MouseText:
                    dl->AddText(ImVec2(tx, y), dimCol, glyph);
                    break;
            }
        }
    }

    byteMenu(f, bytes, known, static_cast<uint16_t>(popupAddr_ & 0xFFFF));
    }
    }
    ImGui::EndChild();
}

void MemoryViewer_ImGui::hexKeys()
{
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
        editAddr_ = -1;
        return;
    }
    ImGui::SetNextFrameWantCaptureKeyboard(true);   // not the Apple II's keys
    ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput || ImGui::IsAnyItemActive()) return;
    if (io.KeyCtrl || io.KeySuper) return;
    const int bpr = bprShown_, rows = rowsShown_;
    const auto moveCursor = [&](int by) {
        if (!sel_.active) {   // a scroll: it suspends "follow", as the wheel and Page Up do
            top_ = mv::stepRows(top_, by >= bpr || by <= -bpr ? by / bpr : 0, bpr);
            userMoved_ = true;
            return;
        }
        const auto to = static_cast<uint16_t>(sel_.end + by);
        if (io.KeyShift) sel_.end = to;
        else sel_ = {true, to, to};
        top_ = mv::keepVisible(top_, rows, bpr, to);
        userMoved_ = true;
    };
    if (io.KeyAlt) return;
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))    moveCursor(-bpr);
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))  moveCursor(bpr);
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow))  { if (sel_.active) moveCursor(-1); }
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) { if (sel_.active) moveCursor(1); }
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) {
        top_ = mv::stepRows(top_, rows - 1, bpr); userMoved_ = true;
        if (sel_.active) { const auto to = static_cast<uint16_t>(sel_.end + (rows - 1) * bpr); sel_ = {true, to, to}; }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) {
        top_ = mv::stepRows(top_, -(rows - 1), bpr); userMoved_ = true;
        if (sel_.active) { const auto to = static_cast<uint16_t>(sel_.end - (rows - 1) * bpr); sel_ = {true, to, to}; }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) { go(0x0000); }
    if (ImGui::IsKeyPressed(ImGuiKey_End, false))  {
        go(static_cast<uint16_t>(0x10000 - rows * bpr));
    }
    if (editAddr_ >= 0 && (!sel_.active || sel_.end != editAddr_ ||
        !mv::editable(set_.source, sel_.end) ||
        static_cast<uint16_t>(sel_.end - top_) / bpr >= rows)) editAddr_ = -1;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (editAddr_ >= 0) editAddr_ = -1;
        else sel_ = {};
        return;
    }
    if (!sel_.active || !mv::editable(set_.source, sel_.end)) return;
    const auto commit = [&](int value) {
        stageEdit(sel_.end, static_cast<uint8_t>(value));
        const auto next = static_cast<uint16_t>(sel_.end + 1);
        sel_ = {true, next, next};
        top_ = mv::keepVisible(top_, rows, bpr, next);
        editAddr_ = -1;
        userMoved_ = true;
    };
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
        if (editAddr_ >= 0 && editDigit_ >= 0) { commit(editDigit_); return; }
        editAddr_ = sel_.end;
        editDigit_ = -1;
    }
    if (editAddr_ >= 0 && ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) editDigit_ = -1;
    // The grid already owns the keyboard. Take every hex digit here so a
    // byte boundary cannot drop input while a new ImGui item takes focus.
    for (ImWchar c : io.InputQueueCharacters) {
        const int digit = hexDigit(c);
        if (digit < 0) continue;
        if (!mv::editable(set_.source, sel_.end)) break;
        if (editAddr_ < 0 || editDigit_ < 0) {
            editAddr_ = sel_.end;
            editDigit_ = digit;
            top_ = mv::keepVisible(top_, rows, bpr, sel_.end);
        } else {
            commit(editDigit_ * 16 + digit);
        }
    }
}

void MemoryViewer_ImGui::byteMenu(const MemoryViewerFrame& f, const uint8_t* bytes,
                                 const uint8_t* known, uint16_t a)
{
    if (!ImGui::BeginPopup("##byte")) return;
    const DebugBank bank = set_.source.kind == DebugBank::Any ? DebugBank{} : mv::sourceBankAt(set_.source, a);
    const DebugBank shown = set_.source.kind == DebugBank::Any ? f.pageBanks[a >> 8] : bank;
    ImGui::TextDisabled("%s", DebugAddress{a, shown}.text().c_str());
    // The menu every address gets (BP / BPMR / BPMW, Watch, the listing, a
    // Memory Viewer) — BP / BPMR / BPMW and the Watch in this bank when a
    // physical one is shown (Debugger_ImGui::applyAddressAction).
    const bool mapped = set_.source.kind == DebugBank::Any ||
                        pom2::physicalCell({a, bank}) == pom2::physicalCell({a, f.pageBanks[a >> 8]});
    address(pom2::debugAddressMenuItems(a, mapped), a, bank);
    ImGui::Separator();
    char item[80];
    std::snprintf(item, sizeof item, "Show $%04X in a new Memory Viewer", a);
    if (ImGui::MenuItem(item)) requestNewViewer(a);
    if (mv::readable(set_.source, known, a) &&
        mv::readable(set_.source, known, static_cast<uint16_t>(a + 1))) {
        const uint16_t word = mv::wordAt(bytes, a);
        std::snprintf(item, sizeof item, "Follow the word at $%04X: $%04X  (double-click)", a, word);
        if (ImGui::MenuItem(item)) go(word);
    }
    if (mv::editable(set_.source, a)) {
        std::snprintf(item, sizeof item, "Type over $%04X  (Enter, or a hex digit)", a);
        if (ImGui::MenuItem(item)) {
            sel_ = {true, a, a};
            editAddr_ = a;
            editDigit_ = -1;
        }
    }
    if (sel_.active && ImGui::MenuItem("Copy as hex")) {
        std::string text;
        for (int i = 0; i < sel_.length(); ++i) {
            const auto cell = static_cast<uint16_t>(sel_.first() + i);
            char b[4];
            if (mv::readable(set_.source, known, cell)) std::snprintf(b, sizeof b, "%02X", bytes[cell]);
            else                                      std::snprintf(b, sizeof b, "--");
            if (!text.empty()) text += (i % 16) ? " " : "\n";
            text += b;
        }
        ImGui::SetClipboardText(text.c_str());
    }
    ImGui::EndPopup();
}

// ── The code view: the Debugger's listing, standing still ────────────────

void MemoryViewer_ImGui::drawCode(const MemoryViewerFrame& f, const Context& ctx)
{
    const float statusH = ImGui::GetTextLineHeightWithSpacing();
    ImGui::BeginChild("##code", ImVec2(0, std::max(4.0f * statusH, ImGui::GetContentRegionAvail().y - statusH)),
                      ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_HorizontalScrollbar);
    bool ready = composeCode(f);
    if (ready) {
        noteKnownStarts(f, ctx);
        const DebugBank before = set_.source;
        codeKeys(f);
        // Tab or Left went to another bank: its bytes, not the ones just laid.
        if (set_.source != before && (ready = composeCode(f))) noteKnownStarts(f, ctx);
    }
    if (!ready) {
        ImGui::TextDisabled("reading...");   // the frame after switching to Code or to a bank
        ImGui::EndChild();
        return;
    }
    {
        pom2::ToolFont mono(ctx.mono);
        pom2::ListingFrame lf;
        lf.memory = codeBytes_.data();
        lf.banks = codeBanks_.data();
        lf.isa = f.isa;
        lf.pc = f.pc;
        lf.running = f.running;
        lf.pcElsewhere = pcElsewhere_;
        lf.breakpoints = &f.breakpoints;
        lf.slotKind = f.slotKind;
        lf.iieClass = f.iie;
        lf.iicClass = f.iicClass;
        lf.evidence = &evidence_;
        pom2::ListingHooks hooks;
        hooks.followOperand = [&](uint16_t target, bool newWindow) {
            if (newWindow) requestNewViewer(target);
            else go(target);
        };
        // Its own scroll: nothing to follow, so the wheel always moves it.
        hooks.scroll = [&](int n) {
            listing_.scrollLines(codeView(f), n);
            listing_.lookingAround = true;
            userMoved_ = true;
        };
        hooks.disabled = [&](pom2::DebugAddress at) {
            return std::binary_search(f.disabledBreakpoints.begin(), f.disabledBreakpoints.end(), at);
        };
        hooks.toggleBreakpoint = [&](uint16_t addr, DebugBank bank, bool isBp, bool wildcard) {
            Request r;
            r.kind = Request::Kind::ToggleBreakpoint;
            r.addr = addr; r.bank = bank; r.isBp = isBp; r.wildcard = wildcard;
            requests_.push_back(r);
        };
        hooks.lineMenu = [&](uint16_t addr, int len, const std::string&, bool isBp, bool wildcard) {
            userMoved_ = true;                 // the line stays under its menu, whatever is followed
            char item[96];
            // The PC and the Debugger's listing go through the CPU's mapping:
            // from a bank it does not see they would name another byte.
            const auto seen = [&](uint16_t a) {
                return pom2::physicalCell({a, codeBanks_[a]}) == pom2::physicalCell({a, f.banks[a]});
            };
            const bool mapped = seen(addr);
            std::snprintf(item, sizeof item, isBp ? "Remove the breakpoint at $%04X" : "Break at $%04X  (BP)", addr);
            if (ImGui::MenuItem(item)) {
                Request r;
                r.kind = Request::Kind::ToggleBreakpoint;
                r.addr = addr; r.bank = codeBanks_[addr]; r.isBp = isBp; r.wildcard = wildcard;
                requests_.push_back(r);
            }
            if (ImGui::MenuItem("Run to here")) {
                Request r; r.kind = Request::Kind::RunToHere; r.addr = addr; r.bank = codeBanks_[addr];
                requests_.push_back(r);
            }
            if (ImGui::MenuItem("Set the PC here", nullptr, false, !f.running && mapped)) {
                Request r; r.kind = Request::Kind::SetPc; r.addr = addr;
                requests_.push_back(r);
            }
            std::snprintf(item, sizeof item, "Show $%04X in the Debugger's listing", addr);
            if (ImGui::MenuItem(item, nullptr, false, mapped)) address(DebugAddressAction::ShowInListing, addr);
            uint16_t target = 0;
            if (len < 2 || !pom2::disasmFollowTarget(codeBytes_.data(), addr, f.isa, target)) return;
            ImGui::Separator();
            const std::string name = ctx.label ? ctx.label(target, codeBanks_[target]) : std::string();
            std::snprintf(item, sizeof item, "Follow $%04X %.40s  (Right)", target, name.c_str());
            if (ImGui::MenuItem(item)) go(target);
            std::snprintf(item, sizeof item, "Operand $%04X", target);
            if (ImGui::BeginMenu(item)) {
                // The bank chosen, where it holds the operand; elsewhere the
                // address alone, as in the CPU view: the bank READ there is
                // not the one a store reaches (ROM over the language card).
                const bool own = set_.source.kind != DebugBank::Any && mv::sourceCovers(set_.source, target) &&
                                 codeBanks_[target] == mv::sourceBankAt(set_.source, target);
                address(pom2::debugAddressMenuItems(target, seen(target)), target,
                        own ? codeBanks_[target] : DebugBank{});
                std::snprintf(item, sizeof item, "Show $%04X in a new Memory Viewer", target);
                if (ImGui::MenuItem(item)) requestNewViewer(target);
                ImGui::EndMenu();
            }
        };
        const uint16_t view = listing_.viewAddr;
        pom2::drawListing(lf, listing_, ctx.label, ctx.ioNames, hooks);
        // "Disassemble from here" moved it: that suspends "follow" as a scroll
        // does, or the next frame would undo it.
        if (listing_.viewAddr != view) userMoved_ = true;
    }
    ImGui::EndChild();
}

bool MemoryViewer_ImGui::composeCode(const MemoryViewerFrame& f)
{
    if (f.banks.size() < 0x10000) return false;
    const uint8_t* known = nullptr;
    const uint8_t* bank = f.bytesFor(set_.source, &known);
    if (!bank) return false;
    codeBytes_.assign(f.cpu.begin(), f.cpu.end());
    codeBanks_.assign(f.banks.begin(), f.banks.end());
    if (set_.source.kind != DebugBank::Any)
        for (uint32_t a = 0; a < 0x10000; ++a) {
            const auto at = static_cast<uint16_t>(a);
            if (!mv::readable(set_.source, known, at)) continue;
            codeBytes_[a] = bank[a];
            codeBanks_[a] = mv::sourceBankAt(set_.source, at);
        }
    pcElsewhere_ = pom2::physicalCell({f.pc, codeBanks_[f.pc]}) != pom2::physicalCell({f.pc, f.banks[f.pc]});
    return true;
}

void MemoryViewer_ImGui::noteKnownStarts(const MemoryViewerFrame& f, const Context& ctx)
{
    knownStarts_.clear();
    evidenceBanks_ = codeBanks_.data();
    evidenceLabel_ = ctx.label;
    const auto mappedNow = [&](const pom2::DebugAddress& at) {
        return at.bank.kind == pom2::DebugBank::Any ||
               pom2::physicalCell(at) == pom2::physicalCell({at.addr, codeBanks_[at.addr]});
    };
    if (!pcElsewhere_) knownStarts_.push_back(f.pc);
    for (const auto& bp : f.breakpoints) if (mappedNow(bp)) knownStarts_.push_back(bp.addr);
    listing_.stated.applyTo({codeBytes_.data(), f.isa, nullptr}, codeBanks_.data(),
                             pcElsewhere_ ? -1 : f.pc, knownStarts_);
    std::sort(knownStarts_.begin(), knownStarts_.end());
    knownStarts_.erase(std::unique(knownStarts_.begin(), knownStarts_.end()), knownStarts_.end());
    evidence_ = [this](uint16_t addr) {
        if (std::binary_search(knownStarts_.begin(), knownStarts_.end(), addr)) return pom2::StartEvidence::Known;
        if (evidenceBanks_ && evidenceLabel_ && !evidenceLabel_(addr, evidenceBanks_[addr]).empty())
            return pom2::StartEvidence::Label;
        return pom2::StartEvidence::None;
    };
}

void MemoryViewer_ImGui::codeKeys(const MemoryViewerFrame& f)
{
    // The execution keys (F5, F7, F8, Space and Ctrl+Down) belong to the
    // Debugger. A stray key in this window must not move the machine.
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) return;
    ImGui::SetNextFrameWantCaptureKeyboard(true);
    ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return;
    const uint8_t* mem = codeBytes_.data();
    const uint16_t cursor = listing_.cursorValid ? listing_.cursorAddr : listing_.viewAddr;
    const auto moveCursor = [&](uint16_t to) {
        listing_.cursorAddr = to; listing_.cursorBank = codeBanks_[to]; listing_.cursorValid = true;
    };
    if (io.KeyAlt || io.KeyCtrl || io.KeySuper) return;
    const bool up = ImGui::IsKeyPressed(ImGuiKey_UpArrow), down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
    if (up || down) {
        const int dir = down ? 1 : -1;
        if (io.KeyShift) {            // one BYTE: resynchronise a listing by hand
            listing_.viewAddr = static_cast<uint16_t>(listing_.viewAddr + dir);
        } else {
            const uint16_t to = listing_.neighbour(codeView(f), cursor, dir);
            moveCursor(to);
            if (std::find(listing_.listed.begin(), listing_.listed.end(), to) == listing_.listed.end())
                listing_.scrollLines(codeView(f), dir);
        }
        userMoved_ = true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false)) {
        uint16_t to = 0;
        if (pom2::disasmFollowTarget(mem, cursor, f.isa, to)) go(to);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false)) back();
    if (ImGui::IsKeyPressed(ImGuiKey_Tab, false)) goToMachine(f, f.pc);
}

// ── The status line ─────────────────────────────────────────────────────

void MemoryViewer_ImGui::drawStatus(const MemoryViewerFrame& f)
{
    std::string line;
    if (set_.mode == mv::Mode::Code) {
        const uint16_t at = here();
        line = DebugAddress{at, codeBanks_.size() == 0x10000 ? codeBanks_[at] : DebugBank{}}.text();
        line += f.running ? "  |  Running" : "  |  Stopped";
        if (pcElsewhere_ && f.banks.size() == 0x10000) line += "  |  PC in " + DebugAddress{f.pc, f.banks[f.pc]}.text();
    } else if (sel_.active && sel_.length() > 1) {
        line = mv::selectionText(sel_) + "  |  " + regionName(sel_.first());
    } else {
        const uint16_t at = here();
        const DebugBank bank = set_.source.kind == DebugBank::Any ? f.pageBanks[at >> 8]
                                                                 : mv::sourceBankAt(set_.source, at);
        line = DebugAddress{at, bank}.text();
        const uint8_t* known = nullptr;
        if (const uint8_t* bytes = f.bytesFor(set_.source, &known); bytes && mv::readable(set_.source, known, at)) {
            char value[32];
            if (const auto previous = comparison_.previousValue(at))
                std::snprintf(value, sizeof value, "  $%02X → $%02X", *previous, bytes[at]);
            else
                std::snprintf(value, sizeof value, " = $%02X", bytes[at]);
            line += value;
        }
        line += std::string("  |  ") + regionName(at);
    }
    if (!status_.empty()) line += "  |  " + status_;
    ImGui::TextDisabled("%s", line.c_str());
    if (ImGui::IsItemHovered() && ImGui::CalcTextSize(line.c_str()).x > ImGui::GetContentRegionAvail().x)
        ImGui::SetTooltip("%s", line.c_str());
}

// ── Find ────────────────────────────────────────────────────────────────

void MemoryViewer_ImGui::search(const MemoryViewerFrame& frame, bool backwards)
{
    std::vector<uint8_t> needle;
    if (searchText_) {
        for (const char* p = searchBuf_; *p; ++p) needle.push_back(static_cast<uint8_t>(*p));
    } else {
        const char* p = searchBuf_;
        while (*p) {
            while (*p == ' ' || *p == ',' || *p == '\t') ++p;
            if (!*p) break;
            const char* start = p;
            while (*p && *p != ' ' && *p != ',' && *p != '\t') ++p;
            unsigned v = 0;
            const auto r = std::from_chars(start, p, v, 16);
            if (r.ec != std::errc{} || r.ptr != p || v > 0xFF) {
                status_ = "Enter hex bytes, for example A9 FF 48.";
                return;
            }
            needle.push_back(static_cast<uint8_t>(v));
        }
    }
    if (needle.empty()) { status_ = "Enter a search term."; return; }
    const DebugBank bank = source();
    const uint8_t* known = nullptr;
    const uint8_t* bytes = frame.bytesFor(bank, &known);
    if (!bytes) { status_ = "Waiting for this memory bank."; return; }
    const uint16_t cursor = !wantsCode() && sel_.active ? sel_.first() : here();
    const int step = searchMatched_ && cursor == searchAddress_ ? (backwards ? -1 : 1) : 0;
    const auto start = static_cast<uint16_t>(cursor + step);
    uint16_t match = 0;
    if (!mv::findBytes(bytes, known, bank, needle, searchText_, start, backwards, match)) {
        status_ = "No match in this view.";
        return;
    }
    go(match);
    if (!wantsCode()) sel_ = {true, match, static_cast<uint16_t>(match + needle.size() - 1)};
    searchMatched_ = true;
    searchAddress_ = match;
    char message[24];
    std::snprintf(message, sizeof message, "Match at $%04X", match);
    status_ = message;
}

// ── Edits: staged under render(), written by flushPendingWrites() ────────

void MemoryViewer_ImGui::stageEdit(uint16_t address, uint8_t value)
{
    if (!writeCallback_) return;
    // The undo record is built at the write (the byte the write REPLACED),
    // never from the read view: RAMRD and RAMWRT may name different banks.
    pendingWrites_.push_back({address, value, /*record=*/true});
}

void MemoryViewer_ImGui::undo()
{
    if (undo_.empty() || !writeCallback_) return;
    const EditRecord r = undo_.back();
    pendingWrites_.push_back({r.address, r.oldValue, false, false});
}

void MemoryViewer_ImGui::redo()
{
    if (redo_.empty() || !writeCallback_) return;
    const EditRecord r = redo_.back();
    pendingWrites_.push_back({r.address, r.newValue, false, true});
}

void MemoryViewer_ImGui::flushPendingWrites()
{
    if (pendingWrites_.empty()) return;
    // Move first: the callback re-enters the host, and a re-entrant call
    // back into the viewer must not see a half-drained queue.
    std::vector<PendingWrite> batch;
    batch.swap(pendingWrites_);
    if (!writeCallback_) return;
    for (const PendingWrite& w : batch) {
        // The I/O page and the slot space are never written from here: a
        // store there is an action (MemoryViewerPolicy.h, editable()).
        if (!mv::editable(DebugBank{}, w.address)) continue;
        auto& from = w.redo ? redo_ : undo_;
        auto& to = w.redo ? undo_ : redo_;
        if (!w.record && (from.empty() || from.back().address != w.address)) continue;
        DebugBank bank = w.record ? DebugBank{} : from.back().bank;
        const int replaced = writeCallback_(w.address, w.value, bank);
        if (replaced < 0) {
            status_ = "Write refused. Check the RAM bank and write target.";
            continue;
        }
        status_.clear();
        if (!w.record) {
            to.push_back(from.back());
            from.pop_back();
            continue;
        }
        if (replaced == w.value) continue;
        redo_.clear();
        undo_.push_back({w.address, uint8_t(replaced), w.value, bank});
        if (undo_.size() > 256) undo_.erase(undo_.begin());
    }
}

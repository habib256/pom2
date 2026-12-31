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

#include "DebugCoordinator.h"

#include "Debugger.h"
#include "debugger/Debugger_ImGui.h"

#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include "Pom2MemoryViewer.h"
#include "Pom2Theme.h"

#include "imgui.h"
#include "imgui_internal.h"   // FindWindowByName / DockId: a new viewer joins viewer 1's node

#include <string>
#include <vector>

namespace pom2 {

DebugCoordinator::DebugCoordinator(EmulationController& controller)
    : controller_(controller),
      frame_(std::make_unique<MemoryViewerFrame>())
{
    for (auto& v : viewers_) {
        v = std::make_unique<MemoryViewer_ImGui>();
        // Edits use visible LC RAM or the CPU write mapping under the same state
        // boundary as CPU stores; a viewer never receives a raw writer.
        // Returns the byte that was replaced, sampled at the WRITE target
        // under the same lock as the store — the viewer builds its undo
        // record from it. Reading it from the grid instead was wrong whenever
        // the read and write banks differ (RAMRD vs RAMWRT under 80STORE).
        v->setWriteCallback([this](uint16_t address, uint8_t value, DebugBank& bank) -> int {
            auto state = controller_.lockState();
            auto& mem = state.memory();
            const auto target = mem.debugBank(address, address < 0xC000);
            if (bank.kind != DebugBank::Any && bank != target) return -1;
            if (target.kind == DebugBank::Aux && mem.ramWorksBankAbsent()) return -1;
            bank = target;
            const uint8_t replaced = address >= 0xD000 ? mem.peekCpuView(address)
                                                       : mem.peekCpuWriteTarget(address);
            // A memory breakpoint on the edited address would latch this as a
            // CPU write, naming whatever instruction ran last — and stop a
            // running machine. The user's own edit is not a stop, not a pass,
            // and leaves a pending hit as it is: Debugger::patchMemory.
            if (address >= 0xD000) {
                if (!mem.patchLanguageCard(address, &value, 1)) return -1;
            } else controller_.debugger().patchMemory(mem, address, &value, 1);
            controller_.noteChangedByHand();    // a Step Back must not silently undo the edit
            return replaced;
        });
    }
}

DebugCoordinator::~DebugCoordinator() = default;

std::array<bool, memview::kViewerCount> DebugCoordinator::openFlags() const
{
    std::array<bool, memview::kViewerCount> open{};
    if (flag_)
        for (int i = 0; i < memview::kViewerCount; ++i) open[static_cast<std::size_t>(i)] = flag_(i);
    return open;
}

int DebugCoordinator::target() const
{
    const int t = memview::showTarget(openFlags(), lastFocused_);
    return t < 0 ? 0 : t;
}

MemoryViewer_ImGui& DebugCoordinator::memoryViewer() noexcept
{
    return *viewers_[static_cast<std::size_t>(target())];
}

bool DebugCoordinator::anyViewerOpen() const
{
    return memview::showTarget(openFlags(), -1) >= 0;
}

void DebugCoordinator::showInMemoryViewer(uint16_t addr, DebugBank bank)
{
    const int i = target();
    if (flag_) flag_(i) = true;
    MemoryViewer_ImGui& v = *viewers_[static_cast<std::size_t>(i)];
    // A viewer on the CPU view stays there when that shows the cell (bytes
    // are typed over in that view only).
    if (bank.kind != DebugBank::Any && v.source().kind == DebugBank::Any) {
        auto st = controller_.lockState();
        if (physicalCell({addr, st.memory().debugBank(addr)}) == physicalCell({addr, bank})) bank = {};
    }
    v.show({addr, bank});
    focusNext_[static_cast<std::size_t>(i)] = true;
    lastFocused_ = i;
}

bool DebugCoordinator::openNewViewer(int addr)
{
    if (!flag_) return false;
    const int i = memview::firstClosed(openFlags());
    if (i < 0) return false;
    MemoryViewer_ImGui& v = *viewers_[static_cast<std::size_t>(i)];
    // A new viewer starts as the one it was opened from looks — its bank,
    // its width — and at the place asked for.
    const int from = memview::showTarget(openFlags(), lastFocused_);
    if (from >= 0) {
        memview::ViewerSettings s = viewers_[static_cast<std::size_t>(from)]->settings();
        s.follow = memview::Follow::None;
        v.setSettings(s);
        if (addr < 0) addr = s.addr;
    }
    flag_(i) = true;
    if (addr >= 0) v.navigateToAddress(addr);
    focusNext_[static_cast<std::size_t>(i)] = true;
    lastFocused_ = i;
    return true;
}

bool DebugCoordinator::runCommand(const std::string& id)
{
    if (id == "memviewer.new") { (void)openNewViewer(); return true; }
    if (id == "memviewer.hex" || id == "memviewer.code") {
        const int i = target();
        if (flag_) flag_(i) = true;
        viewers_[static_cast<std::size_t>(i)]->setMode(id == "memviewer.code" ? memview::Mode::Code
                                                                              : memview::Mode::Hex);
        return true;
    }
    return false;
}

std::string DebugCoordinator::settingsText() const
{
    memview::ViewerArray all{};
    for (int i = 0; i < memview::kViewerCount; ++i)
        all[static_cast<std::size_t>(i)] = viewers_[static_cast<std::size_t>(i)]->settings();
    return memview::serialize(all);
}

void DebugCoordinator::setSettingsText(std::string_view text)
{
    const memview::ViewerArray all = memview::parse(text);
    for (int i = 0; i < memview::kViewerCount; ++i)
        viewers_[static_cast<std::size_t>(i)]->setSettings(all[static_cast<std::size_t>(i)]);
}

void DebugCoordinator::renderMemoryViewers(Debugger_ImGui& debugger)
{
    const std::array<bool, memview::kViewerCount> open = openFlags();
    // What the open viewers need, known before any window is begun: the
    // banks they show, and whether a code view wants every address's bank.
    std::vector<DebugBank> sources;
    bool wantBanks = false;
    for (int i = 0; i < memview::kViewerCount; ++i) {
        if (!open[static_cast<std::size_t>(i)]) continue;
        const MemoryViewer_ImGui& v = *viewers_[static_cast<std::size_t>(i)];
        sources.push_back(v.source());
        wantBanks = wantBanks || v.wantsCode();
    }
    MemoryViewerFrame& f = *frame_;
    f.valid = false;
    bool captured = false;
    // ONE lock for every viewer, taken by the first one actually shown: a
    // closed viewer, or a tab behind another, takes none.
    const auto capture = [&] {
        if (captured) return;
        captured = true;
        auto st = controller_.lockState();
        captureMemoryViewerFrame(st.memory(), sources, wantBanks, f);
        const M6502& cpu = st.cpu();
        f.pc  = cpu.getProgramCounter();
        f.sp  = cpu.getStackPointer();
        f.isa = cpu.instructionSet();
        f.running = controller_.getMode() == EmulationController::Mode::Running;
        f.cycles = st.memory().getCycleCounter();
        f.breakpoints = controller_.debugger().bankBreakpoints();
        f.disabledBreakpoints.clear();
        for (const auto& [at, gate] : controller_.debugger().breakpointGates())
            if (gate.gate.disabled) f.disabledBreakpoints.push_back(at);
    };

    MemoryViewer_ImGui::Context ctx;
    ctx.mono = pom2::monoFont();
    ctx.label   = [&debugger](uint16_t addr, DebugBank bank) { return debugger.symbolLabel(addr, bank); };
    ctx.resolve = [&debugger](std::string_view text, DebugAddress& out) {
        return debugger.resolveLocation(text, out);
    };

    for (int i = 0; i < memview::kViewerCount; ++i) {
        MemoryViewer_ImGui& v = *viewers_[static_cast<std::size_t>(i)];
        if (!open[static_cast<std::size_t>(i)] || !flag_) { v.notShown(); continue; }
        bool& isOpen = flag_(i);
        // The title may say which one; the identity after "###" never
        // changes (imgui.ini, the dock, a personal layout find it by it).
        const char* id = memview::windowId(i);
        const DebugBank bank = v.source();
        const std::string view = bank.kind == DebugBank::Any ? (v.wantsCode() ? "Code" : "Hex")
                               : v.wantsCode() ? "Code " + memview::sourceText(bank) : memview::sourceText(bank);
        const std::string title = std::string(id) + " · " + view + "###" + id;
        ImGui::SetNextWindowSize(ImVec2(720, 520), ImGuiCond_FirstUseEver);
        // A viewer opened from a layout that never knew it: beside viewer 1.
        if (i > 0)
            if (ImGuiWindow* first = ImGui::FindWindowByName(memview::windowId(0)))
                if (first->DockId != 0) ImGui::SetNextWindowDockID(first->DockId, ImGuiCond_FirstUseEver);
        if (focusNext_[static_cast<std::size_t>(i)]) {
            ImGui::SetNextWindowFocus();
            focusNext_[static_cast<std::size_t>(i)] = false;
        }
        if (ImGui::Begin(title.c_str(), &isOpen)) {
            if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) lastFocused_ = i;
            capture();
            v.render(f, ctx);
        } else {
            v.notShown();
        }
        ImGui::End();
    }

    // With every lock released: the bytes typed in, then what each viewer
    // asked of the machine and of the other windows.
    for (int i = 0; i < memview::kViewerCount; ++i) {
        MemoryViewer_ImGui& v = *viewers_[static_cast<std::size_t>(i)];
        v.flushPendingWrites();
        MemoryViewer_ImGui::Request r;
        while (v.takeRequest(r)) {
            using K = MemoryViewer_ImGui::Request::Kind;
            switch (r.kind) {
                case K::Address:
                    if (r.action == DebugAddressAction::ShowInMemoryViewer) {
                        lastFocused_ = i;
                        // This very viewer: an address without a bank keeps the
                        // one chosen, as following it does.
                        if (r.bank.kind == DebugBank::Any) v.navigateToAddress(r.addr);
                        else                               v.show({r.addr, r.bank});
                        focusNext_[static_cast<std::size_t>(i)] = true;
                    } else {
                        debugger.applyAddressAction(controller_, r.action, r.addr,
                                                    memview::windowId(i), r.bank);
                    }
                    break;
                case K::NewViewer:
                    lastFocused_ = i;
                    if (!openNewViewer(r.addr)) v.newViewerUnavailable();
                    break;
                case K::ToggleBreakpoint: {
                    auto st = controller_.lockState();
                    if (r.isBp) controller_.debugger().removeBreakpoint(r.addr, r.wildcard ? DebugBank{} : r.bank);
                    else        controller_.debugger().addBreakpoint(r.addr, r.bank);
                    controller_.syncDebugHook();
                    break;
                }
                case K::RunToHere:
                    controller_.debugRunToCursor(r.addr, r.bank);
                    break;
                case K::SetPc:
                    if (controller_.getMode() != EmulationController::Mode::Running) {
                        auto st = controller_.lockState();
                        st.cpu().setProgramCounter(r.addr);
                        controller_.noteChangedByHand();
                    }
                    break;
                case K::None:
                    break;
            }
        }
    }
}

} // namespace pom2

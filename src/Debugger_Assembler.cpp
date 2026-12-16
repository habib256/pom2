// POM2 — GPL-3.0-or-later
#include "Debugger_ImGui.h"
#include "Assembler6502.h"
#include "DebuggerPatch.h"
#include "EmulationController.h"
#include "Memory.h"
#include "M6502.h"
#include "imgui.h"

#include <charconv>
#include <cstdio>
#include <cstring>

namespace pom2 {
void Debugger_ImGui::drawAssembler(EmulationController& ctrl, const Snapshot& snap)
{
    // (Its header is the Debugger's "Assemble" tab: Debugger_ImGui::drawTools.)
    ImGui::SetNextItemWidth(85);
    ImGui::InputText("Address (hex)", assemblyAddress_, sizeof(assemblyAddress_), ImGuiInputTextFlags_CharsHexadecimal);
    ImGui::SameLine();
    if (ImGui::Button("Use cursor / PC"))
        std::snprintf(assemblyAddress_, sizeof(assemblyAddress_), "%04X",
                      listing_.cursorValid ? listing_.cursorAddr : snap.pc);
    ImGui::SetNextItemWidth(300);
    const bool enter = ImGui::InputText("Instruction", assemblySource_, sizeof(assemblySource_), ImGuiInputTextFlags_EnterReturnsTrue);
    unsigned address = 0;
    const auto parsed = std::from_chars(assemblyAddress_, assemblyAddress_ + std::strlen(assemblyAddress_), address, 16);
    const bool validAddress = parsed.ec == std::errc{} && *parsed.ptr == '\0' && address <= 0xFFFF;
    std::vector<uint8_t> bytes;
    std::string error;
    const bool valid = validAddress && assemble6502(assemblySource_, uint16_t(address), snap.isa, bytes, error);
    if (valid) {
        ImGui::TextUnformatted("Bytes:"); ImGui::SameLine();
        for (uint8_t byte : bytes) { ImGui::Text("%02X", byte); ImGui::SameLine(); }
        ImGui::NewLine();
    } else ImGui::TextWrapped("%s", validAddress ? error.c_str() : "Enter a 16-bit hexadecimal address.");
    // Where the bytes go: the cell the CPU reaches there now ("As mapped"),
    // or a physical bank chosen by name, whatever is mapped — the language
    // card's other $D000 bank, its RAM under ROM or write-protected, aux RAM
    // under RAMWRT off. $E000-$FFFF is the card's one shared 8 KB whichever
    // $D000 bank is named (docs/debugger-banks.md).
    static const char* const kTargets[] = {"As mapped", "main", "aux", "LC bank 1", "LC bank 2"};
    ImGui::SetNextItemWidth(120);
    ImGui::Combo("Target", &assemblyTarget_, kTargets, IM_ARRAYSIZE(kTargets));
    DebugAddress chosen{static_cast<uint16_t>(address), {}};
    switch (assemblyTarget_) {
        case 1: chosen.bank = {DebugBank::Main}; break;
        case 2: chosen.bank = {DebugBank::Aux, snap.auxBank}; break;
        case 3: chosen.bank = {DebugBank::Language, 0, uint8_t(address >= 0xE000 ? 0 : 1)}; break;
        case 4: chosen.bank = {DebugBank::Language, 0, uint8_t(address >= 0xE000 ? 0 : 2)}; break;
        default: break;
    }
    const bool physical = assemblyTarget_ != 0;
    if (physical) {
        const bool fits = valid && bytes.size() <= 0x10000u - address &&
            (assemblyTarget_ <= 2 ? address + bytes.size() <= 0xC000 && (assemblyTarget_ == 1 || snap.iieClass)
                                  : address >= 0xD000);
        ImGui::BeginDisabled(snap.running || !fits);
        if ((ImGui::Button("Assemble into the target") || enter) && !snap.running && fits) {
            auto state = ctrl.lockState();
            if (ctrl.getMode() == EmulationController::Mode::Stopped &&
                state.cpu().instructionSet() == snap.isa &&
                writePhysicalRam(state.memory(), chosen, bytes.data(), bytes.size())) {
                ctrl.rewind().clear();          // as the patch below: a hand edit
                ctrl.noteChangedByHand();
                assemblyStatus_ = "Written to " + chosen.text() + ".";
                std::snprintf(assemblyAddress_, sizeof(assemblyAddress_), "%04X", unsigned(address + bytes.size()) & 0xFFFFu);
            } else assemblyStatus_ = "Write refused: " + chosen.bank.text() + " is not in this machine here.";
        }
        ImGui::EndDisabled();
        if (valid && !fits && !snap.running)
            ImGui::TextUnformatted(assemblyTarget_ <= 2 ? "main and aux cover $0000-$BFFF (aux on a //e)."
                                                        : "The language card covers $D000-$FFFF.");
        if (!assemblyStatus_.empty()) ImGui::TextUnformatted(assemblyStatus_.c_str());
        return;
    }
    ImGui::Checkbox("Allow ROM writes", &allowRomPatch_);
    if (allowRomPatch_ || snap.romPatched)
        ImGui::TextWrapped("System and slot ROM edits are temporary. Original files stay unchanged. I/O is protected.");
    if (snap.romPatched) {
        ImGui::BeginDisabled(snap.running);
        if (ImGui::Button("Restore all ROMs")) {
            auto state = ctrl.lockState();
            if (ctrl.getMode() == EmulationController::Mode::Stopped) {
                state.memory().clearDebugRomPatches();
                ctrl.rewind().clear();
                ctrl.noteChangedByHand();
                allowRomPatch_ = false;
                assemblyStatus_ = "ROM patches cleared.";
            }
        }
        ImGui::EndDisabled();
    }
    const auto bank = valid ? snap.banks[address] : DebugBank{};
    const bool rom = bank.kind == DebugBank::Rom || bank.kind == DebugBank::Slot;
    const bool allowed = !snap.running && valid && bytes.size() <= 0x10000u - address &&
        (rom ? allowRomPatch_ && (address >= 0xD000 ? bank.kind == DebugBank::Rom
                                                   : address + bytes.size() <= 0xCFFF)
             : (address >= 0xD000 ? snap.lcVisible : address + bytes.size() <= 0xC000));
    ImGui::TextWrapped("Stop the CPU to edit the displayed bank. $0010 forces absolute addressing; ; starts a comment.");
    if (valid && rom) ImGui::Text("Target: %s", bank.text().c_str());
    if (valid && !snap.running && !allowed)
        ImGui::TextUnformatted(rom && !allowRomPatch_ ? "ROM writes are disabled." : "Check the mapping and instruction bounds.");
    ImGui::BeginDisabled(!allowed);
    if ((ImGui::Button("Assemble and advance") || enter) && allowed) {
        auto state = ctrl.lockState();
        if (ctrl.getMode() == EmulationController::Mode::Stopped &&
            state.cpu().instructionSet() == snap.isa &&
            patchAssembler(ctrl.debugger(), state.memory(), uint16_t(address),
                              bytes.data(), bytes.size(), snap.banks.data() + address, allowRomPatch_)) {
            // Not noteTimeJump(): a patch is no time jump, and that wiped the
            // stop, so the next Run re-stopped at once (bug hunt 2026-11-07).
            ctrl.rewind().clear();
            // A change by hand, as every other hand edit says it (the Memory
            // Viewer, Set PC, the AI server): a replay barrier here, and an
            // input recording or playback ends — its fingerprints no longer
            // describe this machine. The locked form: `state` holds the lock.
            ctrl.noteChangedByHand();
            // (Suspends the following, as a scroll does; the box is the user's.)
            listing_.lookingAround = true;
            listing_.viewAddr = static_cast<uint16_t>(address);
            assemblyStatus_ = rom ? "ROM patched in memory." : "Instruction written.";
            std::snprintf(assemblyAddress_, sizeof(assemblyAddress_), "%04X", unsigned(address + bytes.size()) & 0xFFFFu);
        } else assemblyStatus_ = "Write refused. Check CPU state and firmware or RAM mapping.";
    }
    ImGui::EndDisabled();
    if (!assemblyStatus_.empty()) ImGui::TextUnformatted(assemblyStatus_.c_str());
}
}

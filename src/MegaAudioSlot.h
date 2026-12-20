// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "SlotPeripheral.h"
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace pom2 {
// [B] a2heaven MEGA Audio User's Guide pp.12-13: the physical slot
// selects the panel independently of the logical audio assignment.
// A dump explicitly associated with that slot enables the window.
class MegaAudioSlot : public SlotPeripheral {
public:
    // [B] a2heaven MEGA Audio User's Guide v0.01 p.12: CFFF, Cn00, C800G.
    // [F] Model a flat dump of the visible window. No evidence yet for
    // private FPGA commands or bank selection. Install before plugging.
    static constexpr std::size_t kPanelBytes = 0x800;
    bool installPanelRom(std::vector<uint8_t> bytes) {
        if (!panelCapable() || bytes.size() != kPanelBytes) return false;
        panelRom_ = std::move(bytes);
        return true;
    }
    bool takesC800() const override { return !panelRom_.empty(); }
    uint8_t expansionRomRead(uint16_t offset) override {
        return offset < panelRom_.size() ? panelRom_[offset] : 0xFF;
    }
    bool peekExpansionRom(uint16_t offset, uint8_t& out) const override {
        if (offset >= panelRom_.size()) return false;
        out = panelRom_[offset];
        return true;
    }
    const std::vector<uint8_t>& panelRom() const { return panelRom_; }
private:
    virtual bool panelCapable() const = 0;
    std::vector<uint8_t> panelRom_;
};
} // namespace pom2

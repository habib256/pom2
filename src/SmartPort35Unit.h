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

// SmartPort35Unit — wraps an owned `Disk35Image` for plug-in into a
// `SmartPortCard` chain. Owned (not borrowed) so each Liron-card unit
// has independent media — the //c+ on-board hub keeps its own pair
// of `Disk35Image` instances via `EmulationController`. On a //c+
// profile the slot card isn't plugged anyway (built-in slot config),
// so no sharing concern.
//
// Block layout: 800K = 1600 × 512 B, 400K = 800, 1.44 MB = 2880 (SuperDrive
// mode only). Sony 3.5" media only; raw 5.25"
// won't load through this unit.

#ifndef POM2_SMARTPORT_35_UNIT_H
#define POM2_SMARTPORT_35_UNIT_H

#include "SmartPortUnit.h"
#include "Disk35Image.h"

#include <memory>

namespace pom2 {

class SmartPort35Unit : public SmartPortUnit
{
public:
    static constexpr std::string_view kKindKey   = "35";
    static constexpr std::string_view kKindLabel = "UniDisk 3.5 (intelligent SmartPort, 800K)";

    SmartPort35Unit();
    ~SmartPort35Unit() override;
    void rescueUnsavedMedia() override;

    std::string_view kindKey()   const override { return kKindKey; }
    std::string_view kindLabel() const override { return kKindLabel; }

    bool     isLoaded()         const override { return img_.isLoaded(); }
    bool     isWriteProtected() const override { return img_.isBlockWriteProtected(); }
    uint32_t blockCount()       const override;
    bool     readBlock (uint32_t idx, uint8_t* out) const override;
    bool     writeBlock(uint32_t idx, const uint8_t* in) override;

    bool     loadImage(const std::string& path) override;
    /// Phase 2 of a two-phase mount: the 800 KB were read unlocked.
    bool     adoptImage(Block512Backing::PreparedImage&& p) override;
    bool     eject() override;
    const std::string& path()      const override { return img_.path(); }
    const std::string& lastError() const override { return lastError_; }

    bool     isFileWriteProtected() const override { return img_.isFileWriteProtected(); }
    void     setHostWriteProtected(bool on) override { img_.setHostWriteProtected(on); }
    bool     isWriteBackEnabled() const override { return img_.isWriteBackEnabled(); }
    void     setWriteBackEnabled(bool on) override { img_.setWriteBackEnabled(on); }
    /// Copies the image's error on failure, as eject()/loadImage() do —
    /// otherwise lastError() reported a stale load error (or nothing).
    bool     saveDirty() override
    {
        if (img_.saveDirty()) return true;
        lastError_ = img_.lastError();
        return false;
    }
    bool     hasUnsavedChanges() const override { return img_.hasUnsavedChanges(); }
    AutosavedMedium* autosavedMedium() override { return &img_; }

    /// Escape hatch for the panel UI when it needs to talk to the
    /// underlying image (e.g. for tracks-changed indicators). Borrowed.
    std::string integrityWarning() const override { return img_.integrityWarning(); }
    Disk35Image& image() { return img_; }
    const Disk35Image& image() const { return img_; }
    void setMfmCapable(bool capable) { img_.setMfmCapable(capable); }

private:
    Disk35Image img_;
    std::string lastError_;
};

} // namespace pom2

#endif // POM2_SMARTPORT_35_UNIT_H

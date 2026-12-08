// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtLegacySettings — what POM2 v1.3.1 saved about VSDrive, read for the
// ADTPro Server window that replaced the Super Serial panel's fields: one
// concern, the upgrade. v1.3.1 kept, per serial card, `vsdrive_enabled_slotN`,
// `vsdrive_path1_slotN`, `vsdrive_path2_slotN`, `vsdrive_read_only1_slotN`
// and `vsdrive_read_only2_slotN` (still written by DevicePanelCoordinator for
// the emulated card's restart at launch). The window has its own keys
// (`adtpro_volume1`…); until it has saved them, the old ones are its drafts —
// or the files a user had typed would be gone from every screen, and a Stop
// then Start would serve nothing and save that.

#ifndef POM2_ADT_LEGACY_SETTINGS_H
#define POM2_ADT_LEGACY_SETTINGS_H

#include "Settings.h"

#include <array>
#include <string>

namespace pom2 {

struct AdtLegacyVsDrive {
    int                        slot = 0;          ///< 0: nothing to take over
    std::array<std::string, 2> volumes;
    std::array<bool, 2>        readOnly{false, false};
};

/// The v1.3.1 set-up to show as the window's drafts: none once the window
/// saved a volume of its own (either `adtpro_volume` key exists, even
/// empty); else the slot whose server is ENABLED and names a file, else the
/// lowest slot that names one.
inline AdtLegacyVsDrive adtLegacyVsDrive(const Settings& settings)
{
    AdtLegacyVsDrive out;
    if (settings.has("adtpro_volume1") || settings.has("adtpro_volume2")) return out;
    for (int pass = 0; pass < 2 && out.slot == 0; ++pass)
        for (int slot = 1; slot <= 7 && out.slot == 0; ++slot) {
            const std::string suffix = "_slot" + std::to_string(slot);
            const bool named = !settings.getString("vsdrive_path1" + suffix, "").empty() ||
                               !settings.getString("vsdrive_path2" + suffix, "").empty();
            if (named && (pass == 1 || settings.getBool("vsdrive_enabled" + suffix, false))) out.slot = slot;
        }
    if (out.slot == 0) return out;
    const std::string suffix = "_slot" + std::to_string(out.slot);
    for (int d = 0; d < 2; ++d) {
        out.volumes[static_cast<std::size_t>(d)] =
            settings.getString("vsdrive_path" + std::to_string(d + 1) + suffix, "");
        out.readOnly[static_cast<std::size_t>(d)] =
            settings.getBool("vsdrive_read_only" + std::to_string(d + 1) + suffix, false);
    }
    return out;
}

} // namespace pom2

#endif // POM2_ADT_LEGACY_SETTINGS_H

// POM2 — GPL-3.0-or-later
#include "SessionSettings.h"
#include "NoSlotClock.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SuperSerialCard.h"
#include <string>

namespace pom2 {
void persistSerialAndClockSettings(Settings& settings, SlotBus& bus,
                                   const NoSlotClock& clock, bool sessionMachineActive)
{
    if (sessionMachineActive) return;
    // Per-slot keys, so the //c's two ports (printer sl1 + modem sl2) each
    // keep their own state; the legacy global keys mirror the primary (the
    // lowest-slot) card for older settings files and the AI control path.
    SuperSerialCard* primary = nullptr;
    for (int slot = 1; slot < SlotBus::kSlotCount; ++slot) {
        auto* ssc = dynamic_cast<SuperSerialCard*>(bus.peripheral(slot));
        if (!ssc) continue;
        if (!primary) primary = ssc;
        const std::string sk = "_slot" + std::to_string(ssc->getSlot());
        // A Hayes modem's port is the BBS it DIALS, not a listener: written
        // as one, the next launch started a telnet listener on the BBS's
        // port and the dial fence (OwnListenerPorts.h) refused that BBS on
        // loopback (bug hunt 2026-12-16, pass 4). So for a Hayes card the quit
        // writes `ssc_listening*` false and leaves the listener's `ssc_port*`
        // as it was. A listener the host refused (its port taken by another
        // program, a second POM2) stays wanted (listenWanted).
        const bool hayes = ssc->hayesActive();
        settings.setBool("ssc_listening" + sk, ssc->listenWanted() && !hayes);
        if (ssc->getPort() && !hayes) settings.setInt("ssc_port" + sk, ssc->getPort());   // 0: the VSDrive host
        settings.setBool("ssc_raw_mode"  + sk, ssc->rawMode());
        settings.setBool("vsdrive_enabled" + sk, ssc->vsDriveActive());
        if (ssc->vsDriveActive()) {
            for (int drive = 0; drive < 2; ++drive) {
                settings.setString("vsdrive_path" + std::to_string(drive + 1) + sk,
                                   ssc->vsDrivePath(drive));
                settings.setBool("vsdrive_read_only" + std::to_string(drive + 1) + sk,
                                 ssc->vsDriveReadOnly(drive));
            }
        }
        settings.setBool("ssc_printer_tap" + sk, ssc->printerTap());
        settings.setString("ssc_cable" + sk, SuperSerialCard::cableKey(ssc->cable()));
        if (!ssc->builtInPort()) {
            settings.setInt("ssc_dsw1" + sk, ssc->dipSwitch1());
            settings.setInt("ssc_dsw2" + sk, ssc->dipSwitch2());
        }
    }
    if (primary) {
        const bool hayes = primary->hayesActive();
        settings.setBool("ssc_listening", primary->listenWanted() && !hayes);
        if (primary->getPort() && !hayes) settings.setInt("ssc_port", primary->getPort());
        settings.setBool("ssc_raw_mode",  primary->rawMode());
    }
    settings.setBool("nsclock_enable", clock.isEnabled());
    settings.setInt ("nsclock_slot",   clock.slot());
}
}  // namespace pom2

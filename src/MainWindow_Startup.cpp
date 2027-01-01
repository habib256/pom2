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

#include "MainWindow.h"
#include "ProfileSwitch.h"

#include "AiControlServer.h"
#include "Apple2Display.h"
#include "AudioCoordinator.h"
#include "CharRomCatalog.h"
#include "EmulationController.h"
#include "FloppySoundDevice.h"
#include "Logger.h"
#include "MediaWritePolicy.h"
#include "NetworkCardSettings.h"
#include "OwnListenerPorts.h"
#include "PanelCatalog.h"
#include "PrinterSoundDevice.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "SlotConfigurationCoordinator.h"
#include "StorageCoordinator.h"
#include "SystemProfile.h"
#include "Utf8Path.h"
#include "VirtualIISoundCatalog.h"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <utility>
#include <vector>

std::optional<pom2::SystemProfile> MainWindow::loadStartupFirmware(bool forceIIPlus)
{
    // Probe a few common locations so the binary works whether launched
    // from build/ or the repo root. Apple IIe (16 KB ROM at $C000-$FFFF
    // with internal I/O ROM in $C100-$CFFF) takes precedence: if
    // roms/apple2e.rom is present we run as a IIe (128 KB, 80-col, IIe
    // soft switches). Otherwise the legacy II+ path runs as before.
    static const char* iieRomCandidates[]   = { "roms/apple2e.rom",
                                                "../roms/apple2e.rom",
                                                "../../roms/apple2e.rom" };
    // The ][+ fallback probes what the ][+ PROFILE probes — apple2p.rom
    // first, then the generic apple2.rom — through the same three roots. The
    // hand-kept list here knew only the generic name, so a user holding
    // apple2p.rom alone got "NO ROM" on a first run while README promised
    // the fallback; applyProfile (which does use the profile's list) never
    // runs on a first run because the auto-probed profile IS the saved one.
    std::vector<std::string> romCandidates;
    for (const auto& probe :
         pom2::profileConfig(pom2::SystemProfile::AppleIIPlus).romProbeOrder)
        for (const char* root : { "", "../", "../../" })
            romCandidates.push_back(std::string(root) + std::string(probe));
    // Char ROM probing. Prefer the 4 KB IIe Enhanced variant (mousetext
    // + lowercase) when running in IIe mode; fall back to the 2 KB II/II+
    // ROM otherwise. Both formats are normalised to AppleWin-style
    // csbits in `Memory::loadCharRom`, so the renderer is uniform.
    static const char* charRomIIeCandidates[] = { "roms/apple2e_char.rom",
                                                  "../roms/apple2e_char.rom",
                                                  "../../roms/apple2e_char.rom" };
    static const char* charRomCandidates[]   = { "roms/apple2_char.rom",
                                                "../roms/apple2_char.rom",
                                                "../../roms/apple2_char.rom" };

    // findResource resolves each candidate against the CWD, the build/-
    // relative roots (dev), and the executable-relative / FHS roots
    // (portable bundle, AppImage, /usr/bin). See ResourcePaths.h.
    //
    // "Present" means it LOADS, not that a file of that name exists: a
    // 0-byte or half-copied roms/apple2e.rom used to put the machine in //e
    // mode, fail to load, and never reach the valid apple2p.rom beside it —
    // the documented fallback (//e → ][+ → //c PAL) only worked for a file
    // that was absent (bug hunt 2026-11-18 round 2). The check is the real
    // loader's own staging step (open, size, read); the constructor holds no
    // lock and the worker is not started, so the file I/O is free here.
    const auto mainRomLoads = [](const std::string& path) {
        Memory::AppleIIRomImage image;
        std::string error;
        if (Memory::prepareAppleIIRom(path.c_str(), image, error)) return true;
        pom2::log().warn("ROM", "Skipping " + path + ": " + error);
        return false;
    };
    const auto firstLoadable = [&](pom2::SystemProfile p) -> std::string {
        if (p == pom2::SystemProfile::AppleIIePAL)
            return pom2::findFirstResourceThat(
                std::vector<std::string>(std::begin(iieRomCandidates),
                                         std::end(iieRomCandidates)),
                mainRomLoads);
        if (p == pom2::SystemProfile::AppleIIPlus)
            return pom2::findFirstResourceThat(romCandidates, mainRomLoads);
        return pom2::findFirstResourceThat(
            pom2::profileConfig(p).romProbeOrder, mainRomLoads);
    };
    // A desktop package ships no firmware (bundle.manifest) — it is fetched
    // on request; the browser bundle keeps the //c and //e ROMs. With neither
    // a //e nor a ][+ ROM but the //c firmware present, the machine is the
    // //c PAL — the browser demo's — and the saved-profile catch-up below
    // installs it, ROM and all. The order itself lives in
    // pom2::defaultProfileForRoms, shared with "Reload ROM"
    // (MainWindow::reloadMissingFirmware).
    if (forceIIPlus) launchProfile_ = pom2::SystemProfile::AppleIIPlus;
    std::string probedRom;
    const auto probed = pom2::defaultProfileForRoms(
        [&](pom2::SystemProfile p) {
            std::string r = firstLoadable(p);
            if (r.empty()) return false;
            probedRom = std::move(r);
            return true;
        },
        !forceIIPlus);
    const bool iiePresent    = probed == pom2::SystemProfile::AppleIIePAL;
    const bool iiPlusPresent = probed == pom2::SystemProfile::AppleIIPlus;
    // Another machine's ROM alone: the saved-profile catch-up installs it.
    const bool otherOnly     = probed && !iiePresent && !iiPlusPresent;
    const bool iieClass      = iiePresent || (otherOnly && probed != pom2::SystemProfile::AppleII);
    if (iiePresent || iiPlusPresent) romPath = probedRom;
    charRomPath.clear();
    // Restore user-selected character ROM locale (toolbar dropdown).
    // ProfileDefault keeps the legacy auto-probe; anything else maps
    // to a specific file in roms/. The override is applied here BEFORE
    // the probe so the very first frame already shows the chosen font
    // — otherwise applyProfile() catches up a few hundred ms later
    // and the user briefly sees the wrong glyphs.
    charRomLocale = pom2::charRomLocaleFromKey(
        settings->getString("char_rom_locale", "default"));
    pom2::ProfileCharRom chosen;
    // …when it is a set for this machine (the switch hook's rule).
    if (charRomLocale != pom2::CharRomLocale::ProfileDefault &&
        pom2::charRomFitsProfile(pom2::charRomEntry(charRomLocale),
            iieClass ? pom2::SystemProfile::AppleIIe : pom2::SystemProfile::AppleIIPlus)) {
        // resolveCharRomPath probes roms/X, ../roms/X, ../../roms/X —
        // same prefix sweep as the legacy IIe probe, so the override
        // works whether POM2 is launched from the repo root or from
        // build/.
        chosen = pom2::loadCatalogCharRom(pom2::charRomEntry(charRomLocale));
        if (!chosen.bytes.empty()) {
            charRomPath = chosen.path;
        } else {
            // File missing — fall through to the legacy probe so we
            // don't end up with a blank screen, and reset the saved
            // locale so the dropdown reflects what actually loaded.
            charRomLocale = pom2::CharRomLocale::ProfileDefault;
        }
    }
    if (charRomPath.empty() && iieClass) {
        for (const char* p : charRomIIeCandidates) {
            std::string r = pom2::findResource(p);
            if (!r.empty()) { charRomPath = r; break; }
        }
    }
    if (charRomPath.empty()) {
        for (const char* p : charRomCandidates) {
            std::string r = pom2::findResource(p);
            if (!r.empty()) { charRomPath = r; break; }
        }
    }

    // Constructor: the CPU worker is not running yet (controller->start()
    // comes later), so the raw accessor is correct here — there is no
    // second thread to be raced by. Everything past start() uses
    // lockState().
    if (iiePresent) {
        controller->memory().setIIEMode(true);
        pom2::applyProfileRamWorks(controller->memory(), *settings, *probed);
        display->setAuxMemory(controller->memory().auxData());
    }

    if (otherOnly) {
        // Loaded by applyProfile(*probed) below, with that machine's bank layout.
        romStatus  = std::string(pom2::profileConfig(*probed).displayName) + " firmware only";
        romLoaded_ = false;
    } else if (controller->memory().loadAppleIIRom(romPath.c_str(), /*pickLower16KFor32K=*/false)) {
        romStatus = std::string(iiePresent ? "IIe (128K): " : "loaded: ") + romPath;
        romLoaded_ = true;
    } else {
        romStatus = std::string("No system ROM loaded: ") + romPath;
        romLoaded_ = false;
        // First-launch newcomer with no firmware: greet them with the
        // Welcome panel (folders + expected filenames + Reload button)
        // instead of leaving them staring at a bare "NO ROM" screen.
        show(pom2::PanelId::Welcome) = true;
    }
    if (chosen.bytes.empty())
        controller->memory().loadCharRom(charRomPath.c_str(), pom2::charRomBank(charRomLocale));
    else
        controller->memory().loadCharRom(chosen.bytes, charRomPath.c_str(), pom2::charRomBank(charRomLocale));
    return probed;
}

void MainWindow::restoreStartupAudio()
{
    namespace fs = std::filesystem;
    // Load the MAME floppy sound samples (head step, motor spin, insert
    // click) for both 5.25" and 3.5" form factors. Each FloppySoundDevice
    // instance stores a single sample bank; we have two — one per form
    // factor — wired to DiskIICard / Sony35Drive / SmartPortCard. Probe
    // paths mirror the ROM probe order; the first directory containing
    // either set wins, the other set degrades to silent if absent.
    static const char* floppySampleDirs[] = {
        "roms/floppy_samples",
        "../roms/floppy_samples",
        "../../roms/floppy_samples",
    };
    for (const char* d : floppySampleDirs) {
        const std::string dir = pom2::findResource(d);
        if (dir.empty() || !fs::is_directory(pom2::fsPath(dir))) continue;
        const bool ok525 = controller->floppySound525().loadSamples(
            dir, FloppySoundDevice::FormFactor::FF525);
        const bool ok35  = controller->floppySound35().loadSamples(
            dir, FloppySoundDevice::FormFactor::FF35);
        if (ok525 || ok35) break;
    }
    // A door and a head stop for the 5.25" drive, when the user fetched them
    // (tools/install_drive_extras.py). Local only — see loadExtras.
    for (const char* d : { "roms/floppy_extras", "../roms/floppy_extras",
                           "../../roms/floppy_extras" }) {
        const std::string dir = pom2::findResource(d);
        if (dir.empty() || !fs::is_directory(pom2::fsPath(dir))) continue;
        if (controller->floppySound525().loadExtras(dir) > 0) break;
    }
    // The recorded ImageWriter II bank (Scott Lawrence, CC BY — see
    // roms/printer_samples/README.txt). Shipped, unlike the Virtual ][ set
    // below; without it the printer is the synthesiser it always was.
    for (const char* d : { "roms/printer_samples", "../roms/printer_samples",
                           "../../roms/printer_samples" }) {
        const std::string dir = pom2::findResource(d);
        if (dir.empty() || !fs::is_directory(pom2::fsPath(dir))) continue;
        if (printerSound->loadRecordedBank(dir)) break;
    }
    // Virtual ][ Disk II / printer / power-switch recordings. Commercial,
    // local only (gitignored, denied from packages). Missing directory
    // leaves the MAME bank as the only one the mixer can select.
    const auto virtualIIDirs = pom2::virtualIISoundDirectories(
        settings->getString("mechanical_sound_path", ""));
    for (const auto& d : virtualIIDirs) {
        if (d.empty()) continue;
        const std::string dir = pom2::findResource(d);
        if (dir.empty() || !fs::is_directory(pom2::fsPath(dir))) continue;
        const bool drives = controller->floppySound525().loadVirtualII(dir);
        (void)controller->floppySound35().loadVirtualII(dir);
        for (const auto& file : pom2::virtualIISoundFiles(pom2::kVirtualIIPrinterSound)) {
            const auto path = pom2::utf8(pom2::fsPath(dir) / pom2::fsPath(file));
            if (fs::is_regular_file(pom2::fsPath(path)) && printerSound->loadSample(path)) break;
        }
        if (drives) break;
    }
    // One call for the whole host-side audio block — levels, mutes, pans,
    // master, downmix — mirroring `audioCoordinator_->persist()` on the way
    // out (MainWindow_Session.cpp). It used to be hand-rolled here in two
    // separate blocks plus a third inside the printer setup, and the copies
    // had already drifted: `printer_sound_pan` and the cassette mute were
    // written on exit and never read back. One function, one keyspace.
    audioCoordinator_->restore(*settings,
                               controller->speaker(),
                               controller->cassette(),
                               controller->floppySound525(),
                               controller->floppySound35(),
                               *printerSound);
}

void MainWindow::configureStartupSlots(std::optional<pom2::SystemProfile> probed)
{
    // Plug all expansion cards in their user-configured slots. The
    // mapping is read from `slot_1_card`..`slot_7_card` settings; absent
    // keys fall back to kDefaultCards (SlotConfigurationCoordinator.cpp).
    // For the machine whose ROM is loaded, and its CPU: the plan drops the
    // cards that machine cannot hold, and the factory picks firmware by the
    // CPU. applyProfile below does it again only for ANOTHER profile, so a
    // saved //e Enhanced kept a ][+'s plan and a ][+ ran on a 65C02.
    activeProfile = probed == pom2::SystemProfile::AppleIIePAL
                        ? pom2::SystemProfile::AppleIIe
                        : pom2::SystemProfile::AppleIIPlus;
    // The lock is free here (the worker starts later in this ctor), but
    // plugSlotsFromSettings takes the handle rather than the mutex on
    // purpose — its other two callers are already holding it.
    {
        auto st = controller->lockState();
        st.cpu().setCpuMode(resolveCpuMode(pom2::profileConfig(activeProfile).defaultCpu));
        plugSlotsFromSettings(st);
    }
    // Any FujiNet card it plugged has its transport still closed — opening
    // one is a blocking syscall and must not happen under the lock above.
    (void)startDeferredFujiNetLinks();
    startDeferredSscListeners();
}

void MainWindow::restoreSony35Media()
{
    namespace fs = std::filesystem;
    // Disk II / HDV / CFFA / SmartPort media are restored by
    // StorageCoordinator::restoreMediaFromSettings(), at the end of
    // plugSlotsFromSettings() above — one pass against the finished topology
    // rather than a second one here.
    //
    // This block used to do it, and it ran AFTER the plug pass, so every image
    // was opened twice at startup. It also called insertDisk() with the
    // default argument, so drive 2 was never restored at all: its path was
    // persisted on exit and silently ignored on the next launch.

    // ── Restore previously-mounted 3.5" disks ─────────────────────────
    // Same pattern as the 5.25" / HDV restore above. Only honour the
    // paths when the file still exists; silently skip otherwise so a
    // moved / deleted image doesn't block startup.
    std::error_code ec;
    // Write-back BEFORE the mount: `mount35` reads the flag off the image
    // to decide what the staged copy inherits, and the drive presents a
    // medium with write-back off as write-protected. Persisting only the
    // paths meant a user who had opted in got the disk back read-only on
    // every launch — and lost the session's writes at the next eject.
    for (int drive = 1; drive < EmulationController::kSony35Drives; ++drive)
        controller->connectExternalSony35(drive, settings->getBool(
            "disk35_connected_" + std::to_string(drive + 1), false));
    for (int drive = 0; drive < EmulationController::kSony35Drives; ++drive) {
        const auto suffix = std::to_string(drive + 1);
        const bool wb = settings->getBool("disk35_writeback_" + suffix,
                                           pom2::mediaWritableByDefault());
        auto& image = controller->disk35(drive);
        image.setWriteBackEnabled(wb);
        const auto path = settings->getString("disk35_path_" + suffix, "");
        const bool present = !path.empty() && fs::is_regular_file(pom2::fsPath(path), ec);
        // Not found (a drive not plugged in yet): keep the key, or the
        // quit-time writer records the empty drive as "" for good.
        if (!path.empty() && !present)
            settings->holdUnresolvedPath("disk35_path_" + suffix);
        const bool mounted = present &&
                             controller->mount35(drive, path, /*click=*/false);
        // Migrate on EVERY path, the empty / missing / failed ones too:
        // skipping it left a legacy `false` on the drive for good, and
        // every disk mounted there later came up write-protected with no
        // UI to undo it (bug hunt 2026-09-29). With nothing mounted there
        // is nothing to notch, and the flag simply reverts.
        std::vector<std::string> warnings;
        image.setWriteBackEnabled(pom2::StorageCoordinator::migrateLegacyWriteBack(
            wb, mounted ? std::vector<std::string>{ path }
                        : std::vector<std::string>{}, warnings));
        for (const auto& w : warnings) pom2::log().warn("Sony35", w);
    }
}

void MainWindow::initializeControlServer()
{
    // Wire the bridge once the emulator core is alive so the server's
    // first request hits a fully-formed emulator. Auto-start only if
    // the last session left it on — fresh users opt in via the panel.
    aiPortInput   = pom2::listenerPortOr(settings->getInt("ai_control_port", aiPortInput),
                                         pom2::AiControlServer::kDefaultPort);
    aiTokenInput  = settings->getString("ai_control_token",  "");
    aiEnvToken_   = pom2::AiControlServer::environmentToken();   // beats it, every start
    aiServer->attach(controller.get(), display.get(), primaryDiskII());
    aiServer->setAuthToken(aiEnvToken_.empty() ? aiTokenInput : aiEnvToken_);
    aiServer->setProfileLabel(std::string(pom2::profileConfig(activeProfile).displayName));
    if (settings->getBool("ai_control_enable", false) &&
        aiServer->start(static_cast<uint16_t>(aiPortInput))) {
        // The guest may not LISTEN on the port the server took (bug hunt 2026-12-09).
        auto st = controller->lockState();
        pom2::reserveOwnListenerPort(st.memory().slotBus(), pom2::AiControlServer::lastListenPort().load());
    }
}

void MainWindow::restoreStartupProfile(std::optional<pom2::SystemProfile> probed, bool forceIIPlus)
{
    const bool iiePresent = probed == pom2::SystemProfile::AppleIIePAL;
    const bool otherOnly = probed && !iiePresent && probed != pom2::SystemProfile::AppleIIPlus;
    // Determine the active profile from what the legacy boot path
    // resolved. If a `system_profile` setting was persisted from a
    // previous launch AND it disagrees with the auto-detected one, the
    // user explicitly picked that profile last time — honour it via a
    // full cold reset via applyProfile() (which the menu also calls).
    // (activeProfile already names the detected one: the card plan above.)
    // `--ii-plus` (forceIIPlus) must win over any persisted profile: it was
    // requested precisely to avoid the IIe path. Without this guard the
    // saved-profile catch-up below would re-apply a saved iie/iic/iic+ and
    // silently defeat the flag. (forceIIPlus already suppressed the IIe ROM
    // probe above, so activeProfile is AppleIIPlus here.)
    //
    // A fresh install (no `system_profile` key) defaults to **//e Enhanced
    // PAL**: 50 Hz European timing is what the French Touch / DIX demo corpus
    // POM2 benchmarks against is written for, and it is a superset machine —
    // 128 K, 65C02, 80 columns, all seven slots free. It is expressed as a
    // default for `getString` rather than as a new `activeProfile` initialiser
    // so the catch-up below runs `applyProfile` for it, which is what actually
    // installs the PAL video standard, the 20280-cycle frame budget and the
    // per-card clock updates. Falls back to the auto-probed profile when no
    // //e ROM was found (a PAL //e with no //e ROM would just fail to boot).
    const std::string defaultProfile =
        iiePresent ? std::string("iie-pal")
                   : otherOnly ? std::string(pom2::profileConfig(*probed).key) : std::string();
    const std::string savedProfile =
        forceIIPlus ? std::string()
                    : settings->getString("system_profile", defaultProfile);
    // The //c DB-15 adapter's own key, decided ONCE from the configuration as
    // it was saved: the pre-split `slot_7_card=chatmauve` is a //c's adapter
    // only when that configuration was a //c's. Read again at every resolve,
    // a runtime //e → //c switch then a relaunch still inherited a //e's
    // slot 7 (bug hunt 2026-12-10); written now, the carry-over never runs.
#ifndef __EMSCRIPTEN__
    pom2::adoptIicMockingboardDefault(*settings);
#endif
    const std::string adapterKey = pom2::slotCardSettingKey(
        pom2::profileConfig(pom2::SystemProfile::AppleIIc), 7);   // iic_rgb_adapter
    if (!settings->has(adapterKey)) {
        const bool iicSaved = pom2::profileConfig(
            pom2::profileFromKey(settings->getString("system_profile", ""))).noPhysicalSlots;
        settings->setString(adapterKey,
            iicSaved && settings->getString("slot_7_card", "") == "chatmauve"
                ? std::string("chatmauve") : std::string());
    }
    if (!savedProfile.empty()) {
        const pom2::SystemProfile saved = pom2::profileFromKey(savedProfile);
        if (saved != activeProfile) {
            // Saved choice differs from auto-probe — re-run the full
            // profile machinery (slots will replug, ROMs reload, etc.).
            // A RESTORE, not a choice: nothing to persist. It also runs
            // before main() can call setKioskMode, so `!settingsReadOnly()`
            // was still true and a `--kiosk` launch wrote state.cfg (bug
            // hunt 2026-10-16). Nothing else writes the key: until the
            // user picks a machine, every launch resolves the default again.
            restoringSavedProfile_ = true;
            applyProfile(saved);
            restoringSavedProfile_ = false;
        }
    }
    // The saved profile may want firmware this tree does not have (a //e
    // chosen before the ROMs went away): its switch is refused and nothing
    // is loaded. Land on the firmware this tree does carry, as a restore.
    if (otherOnly && !romLoaded_ && activeProfile != *probed) {
        restoringSavedProfile_ = true;
        applyProfile(*probed);
        restoringSavedProfile_ = false;
    }
    if (otherOnly && !romLoaded_) show(pom2::PanelId::Welcome) = true;
}

void MainWindow::applyStartupMachineSettings()
{
    // The //c 40/80 key (Machine menu): a physical setting, applied once.
    controller->lockState().memory().setIic40ColumnSwitch(
        settings->getBool("iic_40col_switch", false));
    // The //e Shift-key mod (Machine menu), a wire someone soldered in.
    controller->lockState().memory().setShiftKeyMod(
        settings->getBool("keyboard_shift_key_mod", false));
    // …and the ][ / ][+ ones (0 none, 1 SW2, 2 PADDL2/3, 3 SW0/1).
    controller->lockState().memory().setIiShiftWiring(pom2::PaddleInputs::IiShiftWiring(
        std::clamp(settings->getInt("keyboard_shift_key_mod_ii", 0), 0, 3)));
    // Is anything plugged into the game port (Machine menu)? Default yes.
    controller->lockState().memory().setGamePortConnected(
        settings->getBool("game_port_connected", true));
    controller->lockState().memory().setGamePortThirdButton(
        settings->getBool("game_port_third_button", false));
    controller->lockState().memory().setJoyportMode(settings->getInt("joystick_joyport", 0));
    // The card monitor switch (Display ▸ Card Monitor).
    { auto st = controller->lockState(); applyCardMonitorSetting(); }
    // Profile-specific floppy motor pitch — applies only to the 5.25"
    // bank. The 3.5" instance keeps motorPitch=1.0 because the 35_*.wav
    // samples are already recorded at the Sony 800K cadence, so a pitch
    // bump would over-shift them. applyProfile() already calls
    // setMotorPitch internally; do it here for the paths that don't go
    // through applyProfile (auto-probe matching the saved profile, or
    // no saved profile at all).
    controller->floppySound525().setMotorPitch(floppyMotorPitchForProfile(activeProfile));
    updateDriveSoundBank();

    // The machine's snapshot identity, unconditionally — `applyProfile` step
    // 10 sets it, and the two branches above that SKIP applyProfile (the
    // saved profile already matches the auto-probe, or `--ii-plus`) left it at
    // 0. A zero id makes the guard dead both ways: every snapshot taken this
    // session is stamped "unknown", and a snapshot from a real profile loads
    // onto this machine unchallenged. Cheap and idempotent when applyProfile
    // did run.
    controller->setMachineId(pom2::snapshotMachineId(activeProfile));
    // The saved profile may have replaced the machine used during probing.
    aiServer->setProfileLabel(std::string(pom2::profileConfig(activeProfile).displayName));
}

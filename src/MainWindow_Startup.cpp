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
    // Three roots, so the binary works whether launched from build/ or the
    // repo root. The IIe (16 KB ROM at $C000-$FFFF with internal I/O ROM in
    // $C100-$CFFF) takes precedence over the II+.
    static const char* iieRomCandidates[]   = { "roms/apple2e.rom",
                                                "../roms/apple2e.rom",
                                                "../../roms/apple2e.rom" };
    // The ][+ fallback probes what the ][+ PROFILE probes — apple2p.rom
    // first, then the generic apple2.rom — through the same three roots:
    // no hand-kept list, because applyProfile (which uses the profile's)
    // does not run when the auto-probed profile IS the saved one.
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
    // 0-byte or half-copied roms/apple2e.rom must not hide the valid
    // apple2p.rom beside it. The check is the real loader's own staging step
    // (open, size, read); the constructor holds no lock and the worker is
    // not started, so the file I/O is free here.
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
    // ProfileDefault keeps the auto-probe. Applied BEFORE the probe so the
    // very first frame already shows the chosen font: applyProfile() would
    // catch up only a few hundred ms later.
    charRomLocale = pom2::charRomLocaleFromKey(
        settings->getString("char_rom_locale", "default"));
    pom2::ProfileCharRom chosen;
    // …when it is a set for this machine (the switch hook's rule).
    if (charRomLocale != pom2::CharRomLocale::ProfileDefault &&
        pom2::charRomFitsProfile(pom2::charRomEntry(charRomLocale),
            iieClass ? pom2::SystemProfile::AppleIIe : pom2::SystemProfile::AppleIIPlus)) {
        // resolveCharRomPath sweeps the same three roots as the IIe probe.
        chosen = pom2::loadCatalogCharRom(pom2::charRomEntry(charRomLocale));
        if (!chosen.bytes.empty()) {
            charRomPath = chosen.path;
        } else {
            // File missing: fall through to the probe (no blank screen), and
            // reset the locale so the dropdown shows what actually loaded.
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

    // Constructor: the CPU worker is not running yet, so the raw accessor is
    // correct here. Everything past controller->start() uses lockState().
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
        // No firmware: the Welcome panel (folders + expected filenames +
        // Reload button) rather than a bare "NO ROM" screen.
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
    // The MAME floppy sound samples (head step, motor spin, insert click):
    // one FloppySoundDevice, one bank, per form factor, wired to DiskIICard /
    // Sony35Drive / SmartPortCard. The first directory
    // containing either set wins; the other degrades to silent if absent.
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
    // below; without it the printer is the synthesiser.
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
    // out (MainWindow_Session.cpp): one function, one keyspace.
    audioCoordinator_->restore(*settings,
                               controller->speaker(),
                               controller->cassette(),
                               controller->floppySound525(),
                               controller->floppySound35(),
                               *printerSound);
}

void MainWindow::configureStartupSlots(std::optional<pom2::SystemProfile> probed)
{
    // Absent `slot_N_card` keys fall back to kDefaultCards
    // (SlotConfigurationCoordinator.cpp).
    // For the machine whose ROM is loaded, and its CPU: the plan drops the
    // cards that machine cannot hold, and the factory picks firmware by the
    // CPU. Both must be right HERE: applyProfile below does it again only
    // for ANOTHER profile.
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
    // plugSlotsFromSettings() above: a second pass here would open every
    // image twice.

    // ── Restore previously-mounted 3.5" disks ─────────────────────────
    // A moved / deleted image is skipped, so it doesn't block startup.
    std::error_code ec;
    // Write-back BEFORE the mount: `mount35` reads the flag off the image
    // to decide what the staged copy inherits, and the drive presents a
    // medium with write-back off as write-protected.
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
        // Migrate on EVERY path, the empty / missing / failed ones too: a
        // legacy `false` left on the drive would bring every disk mounted
        // there later up write-protected, with no UI to undo it. With nothing
        // mounted there is nothing to notch, and the flag simply reverts.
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
        // The guest may not LISTEN on the port the server took.
        auto st = controller->lockState();
        pom2::reserveOwnListenerPort(st.memory().slotBus(), pom2::AiControlServer::lastListenPort().load());
    }
}

void MainWindow::restoreStartupProfile(std::optional<pom2::SystemProfile> probed, bool forceIIPlus)
{
    const bool iiePresent = probed == pom2::SystemProfile::AppleIIePAL;
    const bool otherOnly = probed && !iiePresent && probed != pom2::SystemProfile::AppleIIPlus;
    // activeProfile names the auto-detected machine (the card plan above). A
    // persisted `system_profile` that disagrees with it is the user's pick:
    // honoured through applyProfile(), a full cold reset.
    // `--ii-plus` (forceIIPlus) must win over any persisted profile, or the
    // catch-up below would silently defeat the flag. (It already suppressed
    // the IIe ROM probe, so activeProfile is AppleIIPlus here.)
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
    // only when that configuration was a //c's. Written now, so the carry-over
    // in resolve() never runs: read again at every resolve, a runtime
    // //e → //c switch then a relaunch would inherit a //e's slot 7.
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
            // A RESTORE, not a choice: nothing to persist. The flag is
            // needed because this runs before main() can call setKioskMode:
            // `settingsReadOnly()` is still false, and a `--kiosk` launch
            // would write state.cfg. Nothing else writes the key: until the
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
    // bump would over-shift them. Here for the paths that don't go through
    // applyProfile (auto-probe matching the saved profile, or none saved).
    controller->floppySound525().setMotorPitch(floppyMotorPitchForProfile(activeProfile));
    updateDriveSoundBank();

    // The machine's snapshot identity, unconditionally: `applyProfile` step 10
    // sets it, but a launch may SKIP applyProfile (the saved profile matches
    // the auto-probe, or `--ii-plus`). A zero id makes the guard dead both
    // ways: snapshots taken this session are stamped "unknown", and one from
    // a real profile loads onto this machine unchallenged.
    controller->setMachineId(pom2::snapshotMachineId(activeProfile));
    // The saved profile may have replaced the machine used during probing.
    aiServer->setProfileLabel(std::string(pom2::profileConfig(activeProfile).displayName));
}

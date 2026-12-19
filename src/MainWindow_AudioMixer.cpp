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
#include "AudioCoordinator.h"
#include "EmulationController.h"
#include "AudioDevice.h"
#include "AyPanelWidgets.h"
#include "CassetteDevice.h"
#include "DriveSoundPolicy.h"
#include "FloppySoundDevice.h"
#include "PrinterSoundDevice.h"
#include "Settings.h"
#include "SpeakerDevice.h"
#include "Ssi263Voice_ImGui.h"
#include "SystemProfile.h"
#include "Utf8Path.h"
#include "imgui.h"
#include "audiomixer/AudioMixer_ImGui.h"

#include <filesystem>
#include <string>

namespace {
namespace mixer = pom2::audiomixer;

// Compare with what the user saw. Reading each atomic again after drawing
// could turn an external change into a spurious write from an idle slider.
template<class Source>
void sourceRow(const char* label, const char* id, Source& source, float volume, bool muted,
               bool disabled = false)
{
    const float pan = source.pan.load(std::memory_order_relaxed);
    mixer::Channel row{volume, muted, source.lastBufferPeak.load(std::memory_order_relaxed),
                       source.clicksPerSecond.load(std::memory_order_relaxed), pan};
    mixer::drawChannel(label, id, row, disabled);
    if (disabled) return;
    if (row.volume != volume) source.setVolume(row.volume);
    if (row.muted != muted) source.setMuted(row.muted);
    if (row.pan && *row.pan != pan) source.pan.store(*row.pan, std::memory_order_relaxed);
}

void driveRow(const char* label, const char* id, FloppySoundDevice& drive)
{
    const bool missing = !drive.isLoaded();
    const auto name = std::string(label) + (missing ? " (samples missing)" : "");
    sourceRow(name.c_str(), id, drive, drive.getVolume(), drive.isMuted(), missing);
}

void importSounds(pom2::Settings& prefs, const std::string& folder, std::string& status)
{
    // Probing the live bank would race the audio callback and CPU events.
    FloppySoundDevice probe;
    if (!probe.loadVirtualII(folder, &status)) return;
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(pom2::fsPath(folder), ec);
    if (ec) {
        status = "Cannot resolve this folder.";
        return;
    }
    prefs.setString("mechanical_sound_path", pom2::utf8(absolute));
    prefs.setString("mechanical_sound_bank", "auto");
    prefs.setBool("mechanical_sound_import_pending", true);
    status = prefs.save() ? "Sounds validated. Restart POM2 to activate them."
                          : "Could not save the sound folder. Check settings permissions.";
}
} // namespace

void MainWindow::updateDriveSoundBank()
{
    const auto mode = settings->getString("mechanical_sound_bank", "auto");
    const bool compact = activeProfile == pom2::SystemProfile::AppleIIc ||
                         activeProfile == pom2::SystemProfile::AppleIIcPAL ||
                         activeProfile == pom2::SystemProfile::AppleIIcPlus;
    auto& fs525 = controller->floppySound525();
    const bool vii = pom2::useVirtualIIDriveSounds(compact, mode, fs525.virtualIIReady());
    fs525.setBank(vii ? FloppySoundDevice::Bank::VirtualII : FloppySoundDevice::Bank::Mame);
    auto& fs35 = controller->floppySound35();
    fs35.setBank(mode == "virtual2" && fs35.virtualIIReady()
        ? FloppySoundDevice::Bank::VirtualII : FloppySoundDevice::Bank::Mame);
    printerSound->setSampled(mode == "virtual2" && printerSound->sampleReady());
}

void MainWindow::renderAudioMixerWindow()
{
    if (!show(pom2::PanelId::Mixer)) return;

    // The default size has to cover a full row — label column + volume
    // slider + meter + Mute + pan — or the rightmost control lands outside
    // the window with no way to reach it. Scale it, because everything the
    // row is built from (font, padding) scales with the UI zoom while a
    // literal pixel size would not.
    const float uiSc = uiScale_ * dpiScale_;
    ImGui::SetNextWindowPos (ImVec2(80, 80),  ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(540 * uiSc, 320 * uiSc), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Audio Mixer", &show(pom2::PanelId::Mixer))) {
        ImGui::End();
        return;
    }

    auto& dev = controller->audio();
    const float volume = dev.getMasterVolume();
    const bool muted = dev.isMasterMuted();
    mixer::Channel master{volume, muted, dev.getMasterPeak(), dev.getMasterClicksPerSecond()};
    mixer::drawChannel("Master", "master", master);
    if (master.volume != volume) dev.setMasterVolume(master.volume);
    if (master.muted != muted) dev.setMasterMuted(master.muted);
    const bool wasMono = dev.isMonoDownmix();
    bool mono = wasMono;
    mixer::drawStereo(dev.getMasterPeakL(), dev.getMasterPeakR(), mono);
    if (mono != wasMono) dev.setMonoDownmix(mono);

    auto& speaker = controller->speaker();
    sourceRow("Speaker", "spk", speaker, speaker.getVolume(), speaker.isMuted());
    auto& tape = controller->cassette();
    sourceRow("Cassette", "tape", tape, tape.getVolume(), tape.isMuted());

    // One row per live slot. The coordinator checks the slot and card kind
    // again under the machine lock before applying an edit.
    for (const auto& card : audioCoordinator_->captureMixerCards()) {
        if (const auto edit = mixer::drawCard(card)) audioCoordinator_->applyMixerCard(*edit);
    }

    auto& drive = controller->floppySound525();
    if (const auto* selection = mixer::drawBank(settings->getString("mechanical_sound_bank", "auto"),
            drive.virtualIIReady(), drive.bank() == FloppySoundDevice::Bank::VirtualII)) {
        settings->setString("mechanical_sound_bank", selection);
        updateDriveSoundBank();
    }
    if (mixer::drawImport(settings->getString("mechanical_sound_path", ""), soundFolder_, soundImportStatus_))
        importSounds(*settings, soundFolder_, soundImportStatus_);

    driveRow("Disk 5.25\"", "fs525", drive);
    driveRow("Disk 3.5\"", "fs35", controller->floppySound35());
    auto& printer = *printerSound;
    const char* label = printer.sampled() ? "Printer (Virtual ][)" :
        printer.recorded() && printer.recordedReady() ? "Printer (recorded)" : "Printer";
    sourceRow(label, "prn", printer, printer.volume(), printer.muted());

    pom2::drawSsi263VoiceCombo(*settings);
    pom2::aypanel::drawAyVoicingCombo(*settings);
    if (printer.recordedReady()) {
        bool recorded = printer.recorded();
        if (mixer::drawPrinterRecording(recorded)) {
            printer.setRecorded(recorded);
            settings->setBool("printer_sound_recorded", recorded);
        }
    }

    if (const auto frames = mixer::drawBuffer(audioCoordinator_->captureBuffer()))
        audioCoordinator_->pinBuffer(*frames);

    renderMidiSection();
    renderRecordingSection();

    ImGui::Spacing();
    ImGui::TextDisabled("Master is post-mix; per-channel knobs are pre-mix.");
    ImGui::TextDisabled("Bars show last-buffer peak with ~100 ms release.");
    ImGui::TextDisabled("AY cards pan themselves per chip (MAME wiring).");
    ImGui::End();
}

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

// MainWindow_AudioPanels — the ImGui bodies for the audio device panels:
// the consolidated mixer, Le Chat Mauve RGB, Mockingboard, Phasor and the
// Echo+/Cricket speech card. Moved out of MainWindow.cpp verbatim (no logic
// change) for the reason the file-size ratchet exists — the god-object does
// not get to keep 840 lines of panel bodies. None of these touch the
// anonymous-namespace helpers that keep the storage panels in MainWindow.cpp.

#include "MainWindow.h"
#include "scsi/AppleScsiCard.h"
#include "DevicePanelCoordinator.h"
#include "AudioCoordinator.h"
#include "AppleIoNames.h"
#include "Pom2Theme.h"
#include "Via6522.h"
#include "EmulationController.h"

#include "AudioDevice.h"
#include "CassetteDevice.h"
#include "DiskIICard.h"
#include "EchoPlusCard.h"
#include "FloppyEmuDevice.h"
#include "FloppySoundDevice.h"
#include "DriveSoundPolicy.h"
#include "SystemProfile.h"
#include "LeChatMauveCard.h"
#include "LeChatMauve_ImGui.h"
#include "Mockingboard.h"
#include "PhasorCard.h"
#include "PrinterSoundDevice.h"
#include "Ssi263.h"
#include "ProDOSBlockCard.h"
#include "Settings.h"
#include "SmartPortCard.h"
#include "SpeakerDevice.h"

#include "imgui.h"
#include "Utf8Path.h"

#include <cstdio>
#include <filesystem>
#include <string>

// ─── Audio Mixer ─────────────────────────────────────────────────────────
//
// Consolidated mixer panel: one row per source (Master, Speaker, Cassette,
// Mockingboard if plugged, Disk 5.25", Disk 3.5" if its sample bank
// loaded). Sliders + mute checkboxes write directly into the underlying
// atomics on each source / on AudioDevice — no UI-side cache, so cross-
// thread read-back stays consistent. Replaces the two sliders that used
// to live in the Status panel.

namespace {
// The AY voicing (AUDIO-014): which counters every AY in the machine runs —
// the Mockingboard's two, the Phasor's four, the Echo+'s two. Process-wide
// and taken live, like the speech voice: drawn in the Mixer and in the
// Mockingboard panel, one setting behind both.
void drawAyVoicingCombo(pom2::Settings& settings)
{
    int v = pom2::ay::voicing() == pom2::ay::Voicing::Ay8913 ? 1 : 0;
    ImGui::SetNextItemWidth(14.0f * ImGui::GetFontSize());
    if (ImGui::Combo("AY sound chip", &v,
                     "AY-3-8910 (every emulator)\0AY-3-8913 (held periods)\0")) {
        pom2::ay::setVoicing(v ? pom2::ay::Voicing::Ay8913 : pom2::ay::Voicing::Ay8910);
        settings.setString("mockingboard_ay_voicing", v ? "8913" : "8910");
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("How the AY sound chips SOUND (Mockingboard, Phasor, Echo+).\n"
                          "AY-3-8910: the counters every emulator runs.\n"
                          "AY-3-8913: the part on most Mockingboards and the Phasor.\n"
                          "A period lowered below the running count is missed and\n"
                          "the note holds - up to 32 ms for a tone, ~1 s for an\n"
                          "envelope - the 'buggy bass' French Touch measured. A\n"
                          "model fitted to recordings, not to the die (DEV.md).\n"
                          "What a program READS BACK from the chip is unchanged.");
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

    // Row geometry. The columns used to hang off hard-coded 110/160/40/90 px
    // offsets, which do NOT follow uiScale_/dpiScale_ while the text and
    // padding around them do: the pan slider already sat ~100 px past the
    // content edge at this panel's own default size, and every zoom step
    // made it worse. Derive the label column and the meter from the font
    // (which does scale) and let the two sliders share whatever width the
    // window actually offers, so the row stays whole at any scale and in
    // any docked width.
    const float labelColW = 8.0f * ImGui::GetFontSize();

    // `panSrc` is the AudioSource whose stereo placement this row edits,
    // or null for a row that has no placement to offer: the master bus
    // (it IS the stereo field) and the AY cards, which pan themselves
    // per chip from the card's wiring — see AudioDevice.h.
    auto channelRow = [labelColW](const char* label, float& vol, bool& mute,
                         float peak, const char* idSuffix, bool dim,
                         AudioSource* panSrc = nullptr, float clicksArg = -1.0f) {
        const ImGuiStyle& st = ImGui::GetStyle();
        const float em     = ImGui::GetFontSize();
        const float avail  = ImGui::GetContentRegionAvail().x;
        // A label longer than the column (the "(samples missing)" rows)
        // pushes its own row right instead of being overdrawn by the slider.
        const float labelW = std::max(labelColW,
                                      ImGui::CalcTextSize(label).x + st.ItemSpacing.x);
        const float meterW = 3.0f * em;
        const float muteW  = ImGui::GetFrameHeight() + st.ItemInnerSpacing.x
                           + ImGui::CalcTextSize("Mute").x;
        const float fixedW = labelW + meterW + muteW
                           + (panSrc ? 4.0f : 3.0f) * st.ItemSpacing.x;
        // Floor at a still-draggable width: below that the user has shrunk
        // the panel past what the controls need and clipping is on them.
        const float freeW  = std::max(6.0f * em, avail - fixedW);
        const float panW   = panSrc ? std::min(6.5f * em, freeW * 0.40f) : 0.0f;
        const float volW   = freeW - panW;

        if (dim) ImGui::BeginDisabled();
        ImGui::PushID(idSuffix);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(labelW);
        ImGui::SetNextItemWidth(volW);
        const std::string slid = std::string("##v") + idSuffix;
        ImGui::SliderFloat(slid.c_str(), &vol, 0.0f, 2.0f, "%.2f");
        // Tiny activity meter: lets the user confirm at a glance that
        // the channel is actually producing samples (addresses the
        // "doesn't seem connected to the mixer" feedback). Green for
        // safe levels, yellow approaching clip, red at clip.
        ImGui::SameLine();
        const float clamped = std::min(1.0f, std::max(0.0f, peak));
        ImVec4 col(0.20f, 0.80f, 0.20f, 1.0f);
        if      (clamped >= 0.95f) col = ImVec4(0.90f, 0.20f, 0.20f, 1.0f);
        else if (clamped >= 0.70f) col = ImVec4(0.90f, 0.75f, 0.20f, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, col);
        ImGui::ProgressBar(clamped, ImVec2(meterW, 0.0f), "");
        ImGui::PopStyleColor();
        ImGui::SameLine();
        const std::string muteId = std::string("Mute##") + idSuffix;
        ImGui::Checkbox(muteId.c_str(), &mute);
        // Discontinuities per second in THIS source's own output — the
        // crackle detector (AudioSource::clicksPerSecond). A sampled or
        // synthesised source should read nothing here; the 1-bit speaker
        // legitimately steps on every toggle. Shown only when non-zero so
        // a clean mixer stays quiet.
        {
            const float clicks = clicksArg >= 0.0f ? clicksArg
                : (panSrc ? panSrc->clicksPerSecond.load(std::memory_order_relaxed) : 0.0f);
            if (clicks > 0.5f) {
                ImGui::SameLine();
                const ImVec4 c = clicks > 20.0f ? ImVec4(0.90f, 0.20f, 0.20f, 1.0f)
                                                : ImVec4(0.90f, 0.75f, 0.20f, 1.0f);
                ImGui::TextColored(c, "%.0f clicks/s", static_cast<double>(clicks));
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Frame-to-frame jumps above %.2f full-scale in this\n"
                                      "source's own output, per second. A crackle you hear\n"
                                      "comes from the row that shows a number here.",
                                      static_cast<double>(AudioSource::kClickThreshold));
            }
        }
        // Stereo placement for a mono source. Centre (0) is unity on
        // both channels, so leaving it alone reproduces the pre-stereo
        // mix exactly.
        if (panSrc) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(panW);
            float pan = panSrc->pan.load(std::memory_order_relaxed);
            const std::string panId = std::string("##p") + idSuffix;
            // Build the whole readout ourselves: ImGui takes this string
            // as a printf FORMAT applied to the value, and one with no
            // conversion specifier is printed literally — which is how
            // the "centre" case works, and it saves showing a signed
            // number the user would have to decode. Keep it free of any
            // '%' for that reason: a literal one would have to be
            // doubled or snprintf reads past the end of the format.
            char fmt[24];
            if (pan < -0.005f)
                std::snprintf(fmt, sizeof fmt, "L %.2f", -pan);
            else if (pan > 0.005f)
                std::snprintf(fmt, sizeof fmt, "R %.2f",  pan);
            else
                std::snprintf(fmt, sizeof fmt, "centre");
            if (ImGui::SliderFloat(panId.c_str(), &pan, -1.0f, 1.0f, fmt))
                panSrc->pan.store(pan, std::memory_order_relaxed);
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
                panSrc->pan.store(0.0f, std::memory_order_relaxed);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Stereo placement — right-click to centre");
        }
        ImGui::PopID();
        if (dim) ImGui::EndDisabled();
    };

    // ── Master ─────────────────────────────────────────────────────────
    AudioDevice& dev = controller->audio();
    float masterVol = dev.getMasterVolume();
    bool  masterMute = dev.isMasterMuted();
    // The master row carries its own clicks/s: the per-source tally is
    // pre-sum and pre-gain, so clipping and every mixer-side cut (a card
    // plugged, a pan flip, the suspend) show up ONLY here.
    channelRow("Master", masterVol, masterMute, dev.getMasterPeak(),
               "master", false, nullptr, dev.getMasterClicksPerSecond());
    if (masterVol != dev.getMasterVolume()) dev.setMasterVolume(masterVol);
    if (masterMute != dev.isMasterMuted()) dev.setMasterMuted(masterMute);
    // The bus is stereo, so the master needs a meter per channel — the
    // single bar above shows the louder side, which cannot tell a
    // hard-panned card from a centred one.
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("L / R");
        ImGui::SameLine(labelColW);
        // Two bars spanning roughly the volume slider above them — same
        // font-relative unit, so they stay aligned under UI scaling.
        const float barW = 5.6f * ImGui::GetFontSize();
        const auto bar = [barW](float v) {
            const float c = std::min(1.0f, std::max(0.0f, v));
            ImVec4 col(0.20f, 0.80f, 0.20f, 1.0f);
            if      (c >= 0.95f) col = ImVec4(0.90f, 0.20f, 0.20f, 1.0f);
            else if (c >= 0.70f) col = ImVec4(0.90f, 0.75f, 0.20f, 1.0f);
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, col);
            ImGui::ProgressBar(c, ImVec2(barW, 0.0f), "");
            ImGui::PopStyleColor();
        };
        bar(dev.getMasterPeakL());
        ImGui::SameLine();
        bar(dev.getMasterPeakR());
        ImGui::SameLine();
        bool mono = dev.isMonoDownmix();
        if (ImGui::Checkbox("Mono", &mono)) dev.setMonoDownmix(mono);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip(
                "Fold the stereo bus down to a centred image.\n"
                "The Mockingboard pans AY1 left and AY2 right on real\n"
                "hardware, so a single-chip tune plays from one speaker;\n"
                "tick this for mono gear or a centred mix.");
        }
    }
    ImGui::Separator();

    // ── Speaker ────────────────────────────────────────────────────────
    SpeakerDevice& spk = controller->speaker();
    float spkVol = spk.getVolume();
    bool  spkMute = spk.isMuted();
    channelRow("Speaker", spkVol, spkMute,
               spk.lastBufferPeak.load(std::memory_order_relaxed),
               "spk", false, &spk);
    if (spkVol != spk.getVolume()) spk.setVolume(spkVol);
    if (spkMute != spk.isMuted()) spk.setMuted(spkMute);

    // ── Cassette ───────────────────────────────────────────────────────
    CassetteDevice& tape = controller->cassette();
    float tapeVol = tape.getVolume();
    bool  tapeMute = tape.isMuted();
    channelRow("Cassette", tapeVol, tapeMute,
               tape.lastBufferPeak.load(std::memory_order_relaxed),
               "tape", false, &tape);
    if (tapeVol != tape.getVolume()) tape.setVolume(tapeVol);
    if (tapeMute != tape.isMuted()) tape.setMuted(tapeMute);

    // ── Slot audio cards (Mockingboard / Phasor / Echo+) ──────────────
    // One row per LIVE card, not one per alias. Two Mockingboard variants can
    // sit on the bus at once (catalog `mockingboard` = AC and
    // `mockingboard_c` = Sound II are different keys, so the duplicate check
    // does not object); the old `if (mockingboardCard)` showed only whichever
    // was plugged last and the other had no control at all.
    using AC = pom2::AudioCoordinator;
    for (const auto& card : audioCoordinator_->captureMixerCards()) {
        const char* name = "Card";
        const char* idTag = "card";
        switch (card.kind) {
            case AC::CardKind::Mockingboard:    name = "Mockingbd"; idTag = "mb";     break;
            case AC::CardKind::Phasor:          name = "Phasor";    idTag = "phasor"; break;
            case AC::CardKind::EchoPlus:        name = "Echo+";     idTag = "echop";  break;
            case AC::CardKind::EchoPlusTms5220: name = "Echo+ TMS"; idTag = "echotms";break;
            case AC::CardKind::Sam:             name = "S.A.M.";    idTag = "sam";    break;
            case AC::CardKind::PorteParole:     name = "Porte Parole"; idTag = "pparole"; break;
            case AC::CardKind::Alf:             name = "A.L.F.";    idTag = "alf";    break;
        }
        const std::string lbl =
            std::string(name) + " (S" + std::to_string(card.slot) + ")";
        // Slot-qualified so two cards of the same type keep distinct ImGui ids.
        const std::string id = std::string(idTag) + std::to_string(card.slot);
        float vol = card.volume;
        bool mute = card.muted;
        channelRow(lbl.c_str(), vol, mute, card.peak, id.c_str(), false,
                   nullptr, card.clicks);
        if (vol != card.volume || mute != card.muted) {
            // Re-resolves the card under the lock before writing — the row was
            // drawn from a snapshot, and the slot can have been rebuilt since.
            audioCoordinator_->applyMixerCard(
                AC::MixerCardCommand{ card.kind, card.slot, vol, mute });
        }
    }

    // ── Mechanical-sound bank ──────────────────────────────────────────
    // MAME's seek/spin set is the default. Virtual ][ is the Disk II,
    // dot-matrix and power-switch recordings under roms/virtual_ii_sons/
    // — present on this machine or not at all (they are not packaged).
    {
        FloppySoundDevice& fs525 = controller->floppySound525();
        const bool viiReady = fs525.virtualIIReady();
        const bool vii = fs525.bank() == FloppySoundDevice::Bank::VirtualII;
        const auto mode = settings->getString("mechanical_sound_bank", "auto");
        const char* current = mode == "auto" ? "Automatic (by machine)"
                                            : vii ? "Virtual ][" : "MAME samples";
        ImGui::SetNextItemWidth(14.0f * ImGui::GetFontSize());
        if (ImGui::BeginCombo("Drive sounds", current)) {
            if (ImGui::Selectable("Automatic (Disk II: MAME, //c: Virtual II)", mode == "auto")) {
                settings->setString("mechanical_sound_bank", "auto");
                updateDriveSoundBank();
            }
            if (ImGui::Selectable("MAME samples", mode == "mame")) {
                settings->setString("mechanical_sound_bank", "mame");
                controller->floppySound525().setBank(FloppySoundDevice::Bank::Mame);
                controller->floppySound35().setBank(FloppySoundDevice::Bank::Mame);
                printerSound->setSampled(false);
            }
            if (!viiReady) ImGui::BeginDisabled();
            if (ImGui::Selectable("Virtual ][", mode == "virtual2")) {
                settings->setString("mechanical_sound_bank", "virtual2");
                controller->floppySound525().setBank(FloppySoundDevice::Bank::VirtualII);
                if (controller->floppySound35().virtualIIReady())
                    controller->floppySound35().setBank(FloppySoundDevice::Bank::VirtualII);
                printerSound->setSampled(printerSound->sampleReady());
            }
            if (!viiReady) ImGui::EndDisabled();
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Virtual ][ plays its Disk II recordings on the\n"
                              "5.25\" and 3.5\" drives, the matrix-printer take\n"
                              "while printing, and the power switch on cold boot.\n"
                              "Those files stay on this machine — they are not\n"
                              "part of a package.");
    }

    ImGui::SameLine();
    static char soundFolder[2048] = {};
    static std::string soundImportStatus;
    if (ImGui::Button("Import sounds...")) {
        std::snprintf(soundFolder, sizeof(soundFolder), "%s",
                      settings->getString("mechanical_sound_path", "").c_str());
        soundImportStatus.clear();
        ImGui::OpenPopup("Import Virtual II sounds");
    }
    if (ImGui::BeginPopupModal("Import Virtual II sounds", nullptr,
                              ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Choose your local Virtual II sound folder.");
        ImGui::TextUnformatted("Choose a folder containing lecteur/, or Virtual ][ Contents/Resources.");
#ifdef __APPLE__
        ImGui::TextUnformatted("Virtual ][ in /Applications or ~/Applications is detected automatically.");
#endif
        ImGui::SetNextItemWidth(32.0f * ImGui::GetFontSize());
        ImGui::InputText("Folder", soundFolder, sizeof(soundFolder));
        if (ImGui::Button("Validate and use")) {
            // Decode a detached probe: replacing a live bank would race both
            // the mixer callback and CPU events. Activate on the next launch.
            FloppySoundDevice probe;
            if (probe.loadVirtualII(soundFolder, &soundImportStatus)) {
                std::error_code ec;
                const auto absolute = std::filesystem::absolute(soundFolder, ec);
                if (ec) soundImportStatus = "Cannot resolve this folder.";
                else {
                    settings->setString("mechanical_sound_path", pom2::utf8(absolute));
                    settings->setString("mechanical_sound_bank", "auto");
                    settings->setBool("mechanical_sound_import_pending", true);
                    soundImportStatus = settings->save()
                        ? "Sounds validated. Restart POM2 to activate them."
                        : "Could not save the sound folder. Check settings permissions.";
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Close")) ImGui::CloseCurrentPopup();
        if (!soundImportStatus.empty()) ImGui::TextUnformatted(soundImportStatus.c_str());
        ImGui::TextUnformatted("Sound recordings stay in your folder; they are not bundled with POM2.");
        ImGui::EndPopup();
    }

    // ── Disk 5.25" ─────────────────────────────────────────────────────
    {
        FloppySoundDevice& fs525 = controller->floppySound525();
        const bool dim = !fs525.isLoaded();
        float vol = fs525.getVolume();
        bool  mute = fs525.isMuted();
        channelRow(dim ? "Disk 5.25\" (samples missing)" : "Disk 5.25\"",
                   vol, mute,
                   fs525.lastBufferPeak.load(std::memory_order_relaxed),
                   "fs525", dim, &fs525);
        if (!dim) {
            if (vol != fs525.getVolume()) fs525.setVolume(vol);
            if (mute != fs525.isMuted()) fs525.setMuted(mute);
        }
    }

    // ── Disk 3.5" ──────────────────────────────────────────────────────
    {
        FloppySoundDevice& fs35 = controller->floppySound35();
        const bool dim = !fs35.isLoaded();
        float vol = fs35.getVolume();
        bool  mute = fs35.isMuted();
        channelRow(dim ? "Disk 3.5\" (samples missing)" : "Disk 3.5\"",
                   vol, mute,
                   fs35.lastBufferPeak.load(std::memory_order_relaxed),
                   "fs35", dim, &fs35);
        if (!dim) {
            if (vol != fs35.getVolume()) fs35.setVolume(vol);
            if (mute != fs35.isMuted()) fs35.setMuted(mute);
        }
    }

    // ── Printer (synthesised head / platen / carriage) ─────────────────
    // Always shown, like Speaker and Cassette: the source is host-side and
    // not owned by any card, so there is no slot to gate it on. Before this
    // row existed the level and mute persisted in state.cfg but had no
    // in-app control at all — silencing a too-loud printer meant quitting
    // and hand-editing the file.
    {
        float vol  = printerSound->volume();
        bool  mute = printerSound->muted();
        const bool recorded = printerSound->recorded() && printerSound->recordedReady() &&
                              !printerSound->sampled();
        const char* printerLabel = printerSound->sampled() ? "Printer (Virtual ][)"
                                 : recorded               ? "Printer (recorded)"
                                                          : "Printer";
        channelRow(printerLabel, vol, mute,
                   printerSound->lastBufferPeak.load(std::memory_order_relaxed),
                   "prn", false, printerSound.get());
        if (vol != printerSound->volume()) printerSound->setVolume(vol);
        if (mute != printerSound->muted()) printerSound->setMuted(mute);
        // Recorded ImageWriter II or the synthesiser. Only offered when the
        // bank is on this machine; the Virtual ][ take, when selected above,
        // overrides both.
        // The speech chip's voice — every SSI 263 in the machine at once
        // (Mockingboard C / Sound II, Phasor, Echo). Shown whatever is
        // plugged: it is a listening preference, like the printer's.
        {
            using V = pom2::Ssi263::Voice;
            const bool haveRom = pom2::Ssi263::nativeAvailable();
            const auto preference = settings->getString("ssi263_voice", "auto");
            const char* automatic = haveRom ? "Automatic (chip model)" : "Automatic (recorded phonemes)";
            const char* names[] = {"Recorded phonemes", "Formant synthesis",
                                   "Chip model (parameter ROM)"};
            ImGui::SetNextItemWidth(14.0f * ImGui::GetFontSize());
            if (ImGui::BeginCombo("Speech chip voice",
                                  preference == "auto" ? automatic :
                                      names[static_cast<int>(pom2::Ssi263::effectiveVoice())])) {
                if (ImGui::Selectable(automatic, preference == "auto")) {
                    settings->setString("ssi263_voice", "auto");
                    pom2::Ssi263::setVoice(pom2::Ssi263::voiceFromSetting("auto"));
                }
                for (int i = 0; i < 3; ++i) {
                    const V v = static_cast<V>(i);
                    const bool usable = v != V::Native || haveRom;
                    if (!usable) ImGui::BeginDisabled();
                    if (ImGui::Selectable(names[i], preference == pom2::Ssi263::voiceSettingName(v))) {
                        pom2::Ssi263::setVoice(v);
                        settings->setString("ssi263_voice", pom2::Ssi263::voiceSettingName(v));
                    }
                    if (!usable) {
                        ImGui::EndDisabled();
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                            ImGui::SetTooltip("Needs %s (the SSI-263A parameter ROM,\n"
                                              "2 KiB) - not shipped with POM2.",
                                              pom2::Ssi263NativeVoice::kRomPath);
                    }
                }
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("SSI 263 speech (Mockingboard, Phasor, Echo).\n"
                                  "Chip model: computed from the chip's parameter ROM\n"
                                  "and circuit. Automatic selects it when its ROM is present.\n"
                                  "Recorded: 62 takes of a real chip - the pitch and\n"
                                  "filter registers change nothing.\n"
                                  "Formant: an older model from the registers, never\n"
                                  "measured against the chip.");
        }
        drawAyVoicingCombo(*settings);
        if (printerSound->recordedReady()) {
            bool rec = printerSound->recorded();
            if (ImGui::Checkbox("Recorded ImageWriter II sounds", &rec)) {
                printerSound->setRecorded(rec);
                settings->setBool("printer_sound_recorded", rec);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("A real ImageWriter II, recorded by Scott Lawrence\n"
                                  "(CC BY 4.0): the head per print quality, line and\n"
                                  "page feeds, the paper being torn off, the power\n"
                                  "switch. Untick for the synthesised head — the\n"
                                  "better choice for an Epson or a daisy wheel.");
        }
    }

    // ── Device buffer (AudioBufferPolicy.h) ─────────────────────────────
    // The one knob against a crackle the sources did not make: the host's
    // audio thread arriving after the device ran dry. Automatic climbs a
    // rung on late callbacks; a pinned rung is for the user who knows the
    // machine (a Pi behind PipeWire wants 1024 or 2048 and no climb).
    {
        ImGui::Spacing();
        ImGui::Separator();
        const auto buf = audioCoordinator_->captureBuffer();
        char current[64];
        if (buf.pinnedFrames == 0)
            std::snprintf(current, sizeof current, "Automatic (now %u frames, %.0f ms)",
                          buf.periodFrames, buf.bufferMs);
        else
            std::snprintf(current, sizeof current, "%u frames (%.0f ms)",
                          buf.periodFrames, buf.bufferMs);
        ImGui::SetNextItemWidth(14.0f * ImGui::GetFontSize());
        if (ImGui::BeginCombo("Device buffer", current)) {
            if (ImGui::Selectable("Automatic", buf.pinnedFrames == 0))
                audioCoordinator_->pinBuffer(0);
            for (uint32_t f = buf.minFrames; f && f <= buf.maxFrames; f *= 2) {
                char label[48];
                std::snprintf(label, sizeof label, "%u frames (%.0f ms)", f,
                              buf.sampleRate ? 1000.0 * f * buf.periods / buf.sampleRate : 0.0);
                if (ImGui::Selectable(label, buf.pinnedFrames == f))
                    audioCoordinator_->pinBuffer(f);
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip(
                "How much audio the host device holds ahead of the speakers.\n"
                "Too small for this machine and the device runs dry before its\n"
                "thread is scheduled again: a crackle no source row explains.\n"
                "Automatic starts small and doubles the buffer after three late\n"
                "callbacks in ten seconds, and remembers the result for the next\n"
                "launch. Pin a size to stop it moving (more buffer = more delay\n"
                "between a key press and its click).");
        }
        if (buf.appliesAtNextLoad && buf.nextLoadFrames != buf.periodFrames) {
            ImGui::SameLine();
            ImGui::TextDisabled("(%u frames at the next load)", buf.nextLoadFrames);
        }
        ImGui::SameLine();
        if (buf.lateCallbacks > 0) {
            ImGui::TextColored(ImVec4(0.90f, 0.75f, 0.20f, 1.0f),
                               "%llu late callbacks",
                               static_cast<unsigned long long>(buf.lateCallbacks));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Data callbacks that came later than the whole buffer\n"
                                  "could last, since launch — each one was a hole in the\n"
                                  "sound. A number that keeps growing at the top size means\n"
                                  "the machine itself cannot keep real time.");
        } else {
            ImGui::TextDisabled("no late callback");
        }
        // The start-up warm-up (AudioWarmup.h): wide until the machine runs
        // steady, then the speaker lead and the device come down.
        if (buf.warming) {
            if (buf.targetFrames != buf.periodFrames)
                ImGui::TextDisabled("Start-up: wide (speaker lead %.0f ms, device back to %u frames when steady and quiet)",
                                    buf.speakerLeadMs, buf.targetFrames);
            else
                ImGui::TextDisabled("Start-up: wide (speaker lead %.0f ms until the machine runs steady)",
                                    buf.speakerLeadMs);
        } else if (buf.speakerLeadMs > 0.0) {
            ImGui::TextDisabled("Speaker lead %.0f ms", buf.speakerLeadMs);
        }
        if (buf.speakerLeadMs > 0.0) {
            ImGui::SameLine();
            ImGui::TextDisabled("(%llu re-timings, %llu toggles dropped)",
                                static_cast<unsigned long long>(buf.speakerMoves),
                                static_cast<unsigned long long>(buf.speakerDropped));
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("How often the speaker moved its replay position other than by\n"
                                  "playing, and how many speaker toggles it did not play, since\n"
                                  "launch. A few at start-up, after a pause or a reset are normal.\n"
                                  "Numbers that keep growing while a tune plays mean its tempo is\n"
                                  "being bent: please report it.");
        }
    }

    renderMidiSection();
    renderRecordingSection();

    ImGui::Spacing();
    ImGui::TextDisabled("Master is post-mix; per-channel knobs are pre-mix.");
    ImGui::TextDisabled("Bars show last-buffer peak with ~100 ms release.");
    ImGui::TextDisabled("AY cards pan themselves per chip (MAME wiring).");
    ImGui::End();
}

// ─── Le Chat Mauve (slot 7) ──────────────────────────────────────────────

void MainWindow::renderChatMauvePanelWindow()
{
    if (!show(pom2::PanelId::ChatMauve)) return;

    // One acquisition for the snapshot, one for whatever the frame asked for.
    // This panel used to take the bare stateMutex SIX times per frame — once
    // to build the snapshot and once per toggle — through an alias that a
    // slot rebuild could have invalidated between any two of them.
    const auto snap = devicePanelCoordinator_->captureChatMauve();

    ImGui::SetNextWindowPos (ImVec2(1095, 45),  ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(330,  500), ImGuiCond_FirstUseEver);

    auto result = chatMauvePanel->render("Le Chat Mauve###chatMauvePanel",
                                        show(pom2::PanelId::ChatMauve), snap);

    // Re-resolves the card under the lock and applies every requested change
    // in one critical section, then persists the toggles after unlocking.
    devicePanelCoordinator_->applyChatMauve(result);
}

// ─── Mockingboard live state panel ───────────────────────────────────────
//
namespace {
using MockingboardView = pom2::AudioCoordinator::MockingboardSnapshot;
constexpr ImGuiTableFlags kChipTable = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH
                                     | ImGuiTableFlags_SizingStretchProp;

void drawAyVoiceRows(int chip, const std::array<uint8_t, 16>& regs)
{
    for (int ch = 0; ch < 3; ++ch) {
        const int period = regs[2 * ch] | ((regs[2 * ch + 1] & 15) << 8);
        const int level = regs[8 + ch];
        ImGui::TableNextColumn(); ImGui::Text("AY%d %c", chip, 'A' + ch);
        ImGui::TableNextColumn(); ImGui::Text("$%03X", period);
        ImGui::TableNextColumn(); ImGui::TextUnformatted((regs[7] & (1 << ch)) ? "Off" : "On");
        ImGui::TableNextColumn(); ImGui::TextUnformatted((regs[7] & (8 << ch)) ? "Off" : "On");
        ImGui::TableNextColumn();
        if (level & 0x10) ImGui::TextUnformatted("Env");
        else ImGui::Text("%d", level & 15);
    }
}

void drawMockingboardVoices(const MockingboardView& mb)
{
    if (!ImGui::BeginTable("voices", 5, kChipTable)) return;
    for (const char* heading : {"Voice", "Period", "Tone", "Noise", "Level"})
        ImGui::TableSetupColumn(heading);
    ImGui::TableHeadersRow();
    pom2::ScopedMonoFont mono;
    for (int chip = 0; chip < 2; ++chip) {
        const auto& regs = mb.via[chip].ay;
        drawAyVoiceRows(chip, regs);
    }
    ImGui::EndTable();
    if (!ImGui::BeginTable("generators", 4, kChipTable)) return;
    for (const char* heading : {"Chip", "Noise period", "Env period", "Shape"})
        ImGui::TableSetupColumn(heading);
    ImGui::TableHeadersRow();
    for (int c = 0; c < 2; ++c) {
        const auto& regs = mb.via[c].ay;
        ImGui::TableNextColumn(); ImGui::Text("AY%d", c);
        ImGui::TableNextColumn(); ImGui::Text("$%02X", regs[6] & 31);
        ImGui::TableNextColumn(); ImGui::Text("$%04X", regs[11] | (regs[12] << 8));
        ImGui::TableNextColumn(); ImGui::Text("$%X", regs[13] & 15);
    }
    ImGui::EndTable();
}

constexpr const char* kAyRegisterNames[] = {
    "Tone A fine", "Tone A coarse", "Tone B fine", "Tone B coarse",
    "Tone C fine", "Tone C coarse", "Noise period", "Mixer",
    "Level A", "Level B", "Level C", "Envelope fine", "Envelope coarse",
    "Envelope shape", "Port A", "Port B"
};

// A register name and the corresponding value on each physical chip.
void drawMockingboardRegisters(const MockingboardView& mb, bool via)
{
    const int chips = via && mb.sharedVia ? 1 : 2;
    if (!ImGui::BeginTable("registers", chips + 1, kChipTable)) return;
    ImGui::TableSetupColumn("Register", ImGuiTableColumnFlags_WidthStretch, 2.5f);
    for (int c = 0; c < chips; ++c) {
        char name[32];
        if (via) std::snprintf(name, sizeof name, "VIA%d $C%d%02X", c + 1, mb.slot, c * 0x80);
        else std::snprintf(name, sizeof name, "AY%d", c);
        ImGui::TableSetupColumn(name, ImGuiTableColumnFlags_WidthStretch, via ? 1.5f : 1.0f);
    }
    ImGui::TableHeadersRow();
    pom2::ScopedMonoFont mono;
    for (int r = 0; r < 16; ++r) {
        ImGui::TableNextColumn();
        if (via) ImGui::Text("+%X  %s", r, pom2::via6522RegisterName(r));
        else ImGui::Text("R%-2d %s", r, kAyRegisterNames[r]);
        for (int c = 0; c < chips; ++c) {
            ImGui::TableNextColumn();
            const int value = via ? mb.via[c].registers[r] : mb.via[c].ay[r];
            const bool selected = !via && mb.via[c].selectedAyRegister == r;
            if (selected)
                ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ImGui::GetColorU32(ImGuiCol_Header));
            ImGui::Text("$%02X", value);
            if (ImGui::IsItemHovered()) {
                if (via) ImGui::SetTooltip("$%04X = %d", 0xC000 + (mb.slot << 8) + c * 0x80 + r, value);
                else ImGui::SetTooltip("R%d = %d%s", r, value, selected ? " · Selected by AY" : "");
            }
        }
    }
    ImGui::EndTable();
}

void drawViaInterrupts(const std::array<pom2::AudioCoordinator::ViaAySnapshot, 2>& via, int chips)
{
    using Via = pom2::Via6522;
    for (int c = 0; c < chips; ++c) {
        const auto& chip = via[c];
        const auto& r = chip.registers;
        const int acr = r[Via::VIA_ACR];
        ImGui::TextWrapped("VIA%d  /IRQ %s", c + 1, chip.viaIrq ? "asserted" : "released");
        ImGui::TextWrapped("T1 $%04X / latch $%04X · %s%s",
                           r[Via::VIA_T1CL] | (r[Via::VIA_T1CH] << 8),
                           r[Via::VIA_T1LL] | (r[Via::VIA_T1LH] << 8),
                           (acr & 0x40) ? "Free run" : "One shot",
                           (acr & 0x80) ? " · PB7 output" : "");
        ImGui::TextWrapped("T2 $%04X · %s", r[Via::VIA_T2CL] | (r[Via::VIA_T2CH] << 8),
                           (acr & 0x20) ? "PB6 pulse mode" : "Timed mode");
        ImGui::Spacing();
    }

    if (!ImGui::BeginTable("irq_sources", chips + 1, kChipTable)) return;
    ImGui::TableSetupColumn("IRQ source");
    ImGui::TableSetupColumn("VIA1");
    if (chips == 2) ImGui::TableSetupColumn("VIA2");
    ImGui::TableHeadersRow();
    constexpr const char* sources[] = {"T1", "T2", "CB1", "CB2", "Shift", "CA1", "CA2"};
    for (int i = 0; i < 7; ++i) {
        const int mask = 0x40 >> i;
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(sources[i]);
        for (int c = 0; c < chips; ++c) {
            const auto& r = via[c].registers;
            const bool pending = (r[Via::VIA_IFR] & mask) != 0;
            const bool enabled = (r[Via::VIA_IER] & mask) != 0;
            const char* flag = pending ? "Pending" : "Clear";
            const char* gate = enabled ? "Enabled" : "Masked";
            ImGui::TableNextColumn();
            if (pending && enabled) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.68f, 0.3f, 1.0f));
            ImGui::TextWrapped("%s · %s", flag, gate);
            if (pending && enabled) ImGui::PopStyleColor();
        }
    }
    ImGui::EndTable();
}

void drawMockingboardBus(const MockingboardView& mb)
{
    if (!ImGui::BeginTable("bus", 3, kChipTable)) return;
    ImGui::TableSetupColumn("Bus activity");
    for (int c = 0; c < 2; ++c) {
        char name[32];
        std::snprintf(name, sizeof name, "AY%d ($C%d%02X)", c, mb.slot, c * 0x80);
        ImGui::TableSetupColumn(name);
    }
    ImGui::TableHeadersRow();
    ImGui::TableNextColumn();
    ImGui::TextUnformatted("Selected register");
    for (const auto& chip : mb.via) {
        ImGui::TableNextColumn();
        if (chip.selectedAyRegister < 0) ImGui::TextDisabled("None");
        else ImGui::Text("R%d", chip.selectedAyRegister);
    }
    constexpr const char* commands[] = {"Inactive", "Read", "Write", "Latch"};
    ImGui::TableNextColumn();
    ImGui::TextUnformatted("AY command");
    for (const auto& chip : mb.via) {
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(chip.ayCommand < 4 ? commands[chip.ayCommand] : "Unknown");
    }
    using Chip = pom2::AudioCoordinator::ViaAySnapshot;
    const auto row = [&](const char* label, uint32_t Chip::*field) {
        ImGui::TableNextColumn(); ImGui::TextUnformatted(label);
        for (const auto& chip : mb.via) {
            ImGui::TableNextColumn(); ImGui::Text("%u", chip.*field);
        }
    };
    row("VIA writes", &Chip::viaWrites);
    row("AY writes", &Chip::ayWrites);
    row("AY resets", &Chip::ayResets);
    row("Latch", &Chip::cmdLatch);
    row("Write", &Chip::cmdWrite);
    row("Read", &Chip::cmdRead);
    row("Inactive", &Chip::cmdInactive);
    ImGui::EndTable();
}
} // namespace

void MainWindow::renderMockingboardPanelWindow()
{
    if (!show(pom2::PanelId::Mockingboard)) return;

    ImGui::SetNextWindowPos (ImVec2(720, 45),  ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(380, 540), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Mockingboard (VIA + AY state)",
                      &show(pom2::PanelId::Mockingboard),
                      ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }

    const auto mb = audioCoordinator_->captureMockingboard(mockingboardPanelSlot_);
    if (!mb.plugged) {
        ImGui::TextWrapped("No Mockingboard installed. Open Devices → Slot Configuration to add one.");
        ImGui::End();
        return;
    }
    char slotLabel[16];
    std::snprintf(slotLabel, sizeof slotLabel, "Slot %d", mb.slot);
    if (mb.slots.size() > 1) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
        if (ImGui::BeginCombo("##slot", slotLabel)) {
            for (int slot : mb.slots) {
                char name[16];
                std::snprintf(name, sizeof name, "Slot %d", slot);
                if (ImGui::Selectable(name, slot == mb.slot)) mockingboardPanelSlot_ = slot;
            }
            ImGui::EndCombo();
        }
    } else ImGui::TextUnformatted(slotLabel);
    ImGui::SameLine();
    if (mb.slotIrq) ImGui::TextColored(ImVec4(1.0f, 0.68f, 0.3f, 1.0f), "/IRQ asserted");
    else ImGui::TextDisabled("/IRQ released");
    ImGui::SameLine();
    ImGui::TextDisabled("Volume %.0f%%%s", mb.volume * 100.0f, mb.muted ? " (muted)" : "");

    if (ImGui::BeginTabBar("##mb_inspector", ImGuiTabBarFlags_FittingPolicyScroll)) {
        if (ImGui::BeginTabItem("Voices")) {
            drawMockingboardVoices(mb);
            drawAyVoicingCombo(*settings);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Envelope A/B")) {
            ayTracePanel_.render(*controller, mb.slot);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("IRQ & timers")) {
            drawViaInterrupts(mb.via, mb.sharedVia ? 1 : 2);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("VIA")) {
            if (mb.sharedVia) ImGui::TextWrapped("Mockingboard 4c shares VIA1 at $C%d00 and $C%d80.", mb.slot, mb.slot);
            drawMockingboardRegisters(mb, true);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("AY registers")) {
            drawMockingboardRegisters(mb, false);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Bus")) {
            drawMockingboardBus(mb);
            ImGui::EndTabItem();
        }

        const auto& ssiSnap = mb.ssi;
        if (mb.hasSsi && ImGui::BeginTabItem("Speech")) {
            ImGui::TextColored(ImVec4(0.7f, 0.85f, 1.0f, 1.0f),
                               "Sound II SSI263  $C%d40-$C%d44", mb.slot, mb.slot);
            if (ssiSnap.powerDown) {
                ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.4f, 1.0f),
                                   "  CTL=1  →  POWER DOWN (silent)");
            }
            ImGui::TextColored(ssiSnap.aRequest
                                 ? ImVec4(1.0f, 0.6f, 0.2f, 1.0f)
                                 : ImVec4(0.5f, 0.5f, 0.5f, 1.0f),
                               "A/!R: %s",
                               ssiSnap.aRequest ? "REQUEST" : "running");
            const auto& via2 = mb.via[1].registers;
            ImGui::TextWrapped("VIA2 CA1 interrupt %s, flag %s",
                               (via2[14] & 0x02) ? "enabled" : "disabled",
                               (via2[13] & 0x02) ? "pending" : "clear");
            ImGui::TextWrapped("Phoneme $%02X (%d)  remaining %d cycles",
                        ssiSnap.currentPhoneme, ssiSnap.currentPhoneme,
                        ssiSnap.phonemeRemainingCycles);
            ImGui::TextWrapped("Writes since reset %u  |  IRQ %s",
                        ssiSnap.phonemeWriteCount,
                        ssiSnap.irqEnabled ? "enabled" : "disabled");
            ImGui::TextWrapped("Registers  $00=%02X  $01=%02X  $02=%02X  $03=%02X  $04=%02X",
                        ssiSnap.regs[0], ssiSnap.regs[1], ssiSnap.regs[2],
                        ssiSnap.regs[3], ssiSnap.regs[4]);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    ImGui::End();
}

// ─── Phasor ──────────────────────────────────────────────────────────────

void MainWindow::renderPhasorPanelWindow()
{
    if (!show(pom2::PanelId::Phasor)) return;

    ImGui::SetNextWindowPos (ImVec2(720, 45),  ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(640, 560), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Phasor (mode + 2×VIA + 4×AY)",
                      &show(pom2::PanelId::Phasor),
                      ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }

    // One acquisition for VIAs + AYs + mode + level, with the card resolved
    // from the live SlotBus inside it.
    const auto ph = audioCoordinator_->capturePhasor();
    if (!ph.plugged) {
        ImGui::TextWrapped("No Phasor installed. Open Devices → Slot Configuration.");
        ImGui::End();
        return;
    }
    const auto mode = static_cast<PhasorCard::Mode>(ph.mode);
    const bool compatible = mode == PhasorCard::PH_Mockingboard;
    const bool native = mode == PhasorCard::PH_Phasor;
    const bool echo = mode == PhasorCard::PH_EchoPlus;
    const auto accessible = [&](int chip) {
        return chip < 4 && (native || (compatible && (chip == 0 || chip == 2)) || (echo && chip >= 2));
    };
    const int firstChip = echo ? 2 : 0;
    const char* name = compatible ? "Mockingboard compatible" :
        native ? "Phasor native" : echo ? "Echo+" : "Unmapped mode";
    ImGui::TextWrapped("Slot %d · %s", ph.slot, name);
    ImGui::TextWrapped("AY clock ×%d · %s · /IRQ %s", ph.clockScale,
                       native ? "AY0–AY3 accessible" : compatible ? "AY0 and AY2 accessible" :
                       echo ? "AY2 and AY3 accessible" : "No AY accessible",
                       ph.slotIrq ? "asserted" : "released");
    if (compatible) ImGui::TextDisabled("AY1 and AY3 are inaccessible in this mode.");

    if (ImGui::BeginTabBar("##phasor_views", ImGuiTabBarFlags_FittingPolicyScroll)) {
        if (ImGui::BeginTabItem("Voices")) {
            if (!native && !compatible && !echo) {
                ImGui::TextDisabled("No AY registers mapped in this mode.");
            } else if (ImGui::BeginTable("##phasor_voices", 5, kChipTable)) {
                for (const char* heading : {"Voice", "Period", "Tone", "Noise", "Level"})
                    ImGui::TableSetupColumn(heading);
                ImGui::TableHeadersRow();
                pom2::ScopedMonoFont mono;
                for (int chip = 0; chip < 4; ++chip) {
                    if (!accessible(chip)) continue;
                    drawAyVoiceRows(chip, ph.ay[chip].regs);
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("IRQ & timers")) {
            drawViaInterrupts(ph.via, 2);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("VIA")) {
            if (ImGui::BeginTable("##phasor_via", 3, kChipTable)) {
                ImGui::TableSetupColumn("Register", ImGuiTableColumnFlags_WidthStretch, 2.5f);
                ImGui::TableSetupColumn("VIA1");
                ImGui::TableSetupColumn("VIA2");
                ImGui::TableHeadersRow();
                pom2::ScopedMonoFont mono;
                for (int reg = 0; reg < 16; ++reg) {
                    ImGui::TableNextColumn();
                    ImGui::Text("+%X %s", reg, pom2::via6522RegisterName(reg));
                    for (const auto& via : ph.via) {
                        ImGui::TableNextColumn();
                        ImGui::Text("$%02X", via.registers[reg]);
                    }
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }
        if ((native || compatible || echo) && ImGui::BeginTabItem("Registers")) {
            constexpr const char* chips[] = {"AY0", "AY1", "AY2", "AY3", "None"};
            const auto choose = [&](const char* label, int& value, int& preference, int count, int excluded) {
                ImGui::SetNextItemWidth(7.0f * ImGui::GetFontSize());
                if (!ImGui::BeginCombo(label, chips[value])) return;
                for (int i = 0; i < count; ++i) {
                    ImGui::BeginDisabled(i == excluded || (i < 4 && !accessible(i)));
                    if (ImGui::Selectable(chips[i], value == i)) preference = value = i;
                    ImGui::EndDisabled();
                }
                ImGui::EndCombo();
            };
            int selected = accessible(phasorAy_) ? phasorAy_ : firstChip;
            choose("Chip", selected, phasorAy_, 4, -1);
            int compare = accessible(phasorCompareAy_) && phasorCompareAy_ != selected
                ? phasorCompareAy_ : 4;
            choose("Compare with", compare, phasorCompareAy_, 5, selected);
            const bool comparing = compare < 4;
            if (ImGui::BeginTable("##phasor_ay", comparing ? 3 : 2, kChipTable)) {
                ImGui::TableSetupColumn("Register", ImGuiTableColumnFlags_WidthStretch, 2.5f);
                ImGui::TableSetupColumn(chips[selected]);
                if (comparing) ImGui::TableSetupColumn(chips[compare]);
                ImGui::TableHeadersRow();
                pom2::ScopedMonoFont mono;
                for (int reg = 0; reg < 16; ++reg) {
                    ImGui::TableNextColumn(); ImGui::Text("R%-2d %s", reg, kAyRegisterNames[reg]);
                    ImGui::TableNextColumn(); ImGui::Text("$%02X", ph.ay[selected].regs[reg]);
                    if (comparing) {
                        ImGui::TableNextColumn();
                        if (ph.ay[selected].regs[reg] != ph.ay[compare].regs[reg])
                            ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, ImGui::GetColorU32(ImGuiCol_Header));
                        ImGui::Text("$%02X", ph.ay[compare].regs[reg]);
                    }
                }
                ImGui::EndTable();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Bus")) {
            ImGui::Text("Volume %.0f%%%s", ph.volume * 100.0f, ph.muted ? " (muted)" : "");
            for (int chip = 0; chip < 2; ++chip)
                ImGui::TextWrapped("VIA%d · %u writes", chip + 1, ph.viaWrites[chip]);
            for (int chip = 0; chip < 4; ++chip)
                ImGui::TextWrapped("AY%d · %u writes · %u resets", chip, ph.ay[chip].writes, ph.ay[chip].resets);
            const int ioPage = 8 + ph.slot;
            ImGui::TextWrapped("Mode switches: $C0%X8 Mockingboard · $C0%XD Phasor", ioPage, ioPage);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

// ─── Echo+ ───────────────────────────────────────────────────────────────

void MainWindow::renderEchoPlusPanelWindow()
{
    if (!show(pom2::PanelId::EchoPlus)) return;

    ImGui::SetNextWindowPos (ImVec2(720, 45),  ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(420, 400), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Echo+ (SSI263 speech)", &show(pom2::PanelId::EchoPlus),
                      ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }

    const auto ep = audioCoordinator_->captureEchoPlus();
    if (!ep.plugged) {
        ImGui::TextDisabled("No Echo+ plugged. Use Hardware → Slot "
                            "Configuration to assign it to a slot.");
        ImGui::End();
        return;
    }
    const auto& s = ep.chip;
    const bool slotIrq = ep.slotIrq;
    ImGui::Text("Slot %d  |  Volume: %.2f %s",
                ep.slot, ep.volume, ep.muted ? "(MUTED)" : "");
    ImGui::TextColored(slotIrq
                         ? ImVec4(1.0f, 0.6f, 0.2f, 1.0f)
                         : ImVec4(0.5f, 0.5f, 0.5f, 1.0f),
                       "Slot IRQ: %s", slotIrq ? "ASSERTED (low)" : "released");
    ImGui::Separator();

    // ── Live chip state ───────────────────────────────────────────────
    if (s.powerDown) {
        ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.4f, 1.0f),
                           "CTL=1  →  POWER DOWN (silent)");
    } else {
        ImGui::Text("CTL=0  →  RUN");
    }
    const char* modeStr =
        (s.mode == pom2::Ssi263::MODE_IRQ_DISABLED)                    ? "00 IRQ disabled" :
        (s.mode == pom2::Ssi263::MODE_FRAME_IMMEDIATE_INFLECTION)      ? "01 Frame imm. infl." :
        (s.mode == pom2::Ssi263::MODE_PHONEME_IMMEDIATE_INFLECTION)    ? "10 Phon. imm. infl." :
        (s.mode == pom2::Ssi263::MODE_PHONEME_TRANSITIONED_INFLECTION) ? "11 Phon. trans. infl." :
                                                                          "??";
    ImGui::Text("Mode: %s  |  IRQ enable: %s",
                modeStr, s.irqEnabled ? "yes" : "no");
    ImGui::TextColored(s.aRequest
                         ? ImVec4(1.0f, 0.6f, 0.2f, 1.0f)
                         : ImVec4(0.5f, 0.5f, 0.5f, 1.0f),
                       "A/!R: %s", s.aRequest ? "REQUEST (phoneme done)"
                                              : "running");
    ImGui::Text("Current phoneme: $%02X (%d)",
                s.currentPhoneme, s.currentPhoneme);
    ImGui::Text("Duration remaining: %d cycles (≈ %.1f ms)",
                s.phonemeRemainingCycles,
                s.phonemeRemainingCycles / 1022.727);
    ImGui::Text("Phoneme writes since reset: %u",
                s.phonemeWriteCount);
    ImGui::Separator();

    // ── Register dump ──────────────────────────────────────────────────
    ImGui::TextDisabled("SSI263 registers ($Cs00-$Cs04):");
    const char* labels[5] = {
        "$00 DURPHON", "$01 INFLECT", "$02 RATEINF",
        "$03 CTTRAMP", "$04 FILFREQ"
    };
    for (int r = 0; r < 5; ++r) {
        ImGui::Text("%s = $%02X (%3u)", labels[r], s.regs[r], s.regs[r]);
    }
    ImGui::Separator();

    // ── Status footer ──────────────────────────────────────────────────
    ImGui::TextWrapped(
        "Audio: live — 62-phoneme PCM blob (ported from AppleWin) "
        "resampled from 22050 Hz to the host rate, scaled by the AMP "
        "register. Power-down (CTL=1) or FILFREQ=$FF squelches output.");

    ImGui::End();
}

// ─── Disk II ─────────────────────────────────────────────────────────────

void MainWindow::updateAutoTurbo()
{
    // Auto-turbo: while a disk is actively streaming, crank the CPU to ~60x
    // emulated so loads don't crawl at 1 MHz. Two activity sources:
    //
    //   • DiskII (5.25"): the motor line. Multi-instance friendly — one card
    //     spinning up is enough to enter turbo; all must be idle to leave it.
    //   • ProDOS hard disk (ProDOSHardDiskCard): no motor line, so the byte-
    //     loop firmware streams blocks at the plain CPU rate and HD games
    //     (e.g. Nox Archaist) load far slower than a 5.25" game that gets the
    //     motor-on turbo. Treat recent HDV data-port activity as the same
    //     "busy" signal; the card decays it over a few frames so a multi-block
    //     load stays in turbo end-to-end, then drops back for gameplay.
    //
    // Called every frame from render() (NOT from renderDiskPanelWindow, which
    // early-returns when its window is hidden — the default).
    bool anyMotorOn = false;
    for (auto* c : diskIICards()) {
        if (c && c->isMotorOn()) { anyMotorOn = true; break; }
    }
    // Decay + poll EVERY block card (HDV + CFFA can coexist) so a load on
    // either keeps turbo engaged. tickActivityDecay() must run on each card
    // (not short-circuit) so their independent decay counters all advance.
    bool hdvBusy = false;
    const auto blocks = blockCards();
    for (auto* dev : blocks) {
        dev->tickActivityDecay();
        if (dev->isBusy()) hdvBusy = true;
    }
    // SmartPort units carry the same hysteretic counter but are NOT
    // ProDOSBlockCards, so `blockCards()` never sees them. Until this loop
    // existed their counters were bumped and never bled off, and — more
    // than a stuck LED — SmartPort media sat outside disk turbo entirely.
    // That is the //c / //c+ boot path for 3.5" and HDV, so the machines
    // most dependent on it were the ones loading at 1 MHz while an HDV card
    // in a //e got ~60×.
    const auto smartPorts = smartPortCards();
    for (auto* sp : smartPorts) {
        for (size_t u = 0; u < pom2::SmartPortCard::kMaxUnits; ++u) {
            if (auto* unit = sp->unit(u)) {
                unit->tickActivityDecay();
                if (unit->isBusy()) hdvBusy = true;
            }
        }
    }
    for (int slot = 1; slot <= 7; ++slot) {
        auto* card = controller->memory().slotBus().peripheral(slot);
        if (auto* scsi = dynamic_cast<pom2::scsi::AppleScsiCard*>(card)) {
            for (int bay = 0; bay < scsi->bayCount(); ++bay) {
                auto& disk = scsi->disk(bay);
                disk.tickActivityDecay();
                if (disk.isBusy()) hdvBusy = true;
            }
        }
    }
    const bool anyBusy       = anyMotorOn || hdvBusy;
    const bool turboEligible =
        diskTurboWhileMotor &&
        (!diskIICards().empty() || !blocks.empty() || !smartPorts.empty());
    // The override is COMPOSED by the controller, not stashed here. This used
    // to save `getCyclesPerFrame()` into a MainWindow member before writing
    // 1 M, and restore that member when the drive stopped — so anything that
    // changed the machine's speed DURING the burst was silently reverted:
    // a profile switch to PAL (20280) or a //c+ (68180) mid-load came back as
    // whatever was current when the motor spun up, and a speed-menu change
    // while loading never took effect at all. `setTurboOverride` /
    // `clearTurboOverride` keep the base in the controller, so the exit
    // restores the CURRENT base whoever set it (EmulationController.h).
    constexpr int kDiskTurboCyclesPerFrame = 1'000'000;   // ~60× emulated
    if (turboEligible) {
        if (anyBusy && !diskTurboActive) {
            controller->setTurboOverride(kDiskTurboCyclesPerFrame);
            diskTurboActive = true;
        } else if (!anyBusy && diskTurboActive) {
            controller->clearTurboOverride();
            diskTurboActive = false;
        }
    } else if (diskTurboActive) {
        controller->clearTurboOverride();
        diskTurboActive = false;
    }
}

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

// MainWindow — the Audio Mixer's "Recording" section (AUDIO-013): the
// Mockingboard's AY writes as VGM or YM, and the mixed bus as WAV.
//
// The AY capture lives in the card (MockingboardCard::startAyCapture), fed
// by the same cycle-stamped event every AY write already produces, so it
// costs nothing when idle and is exact when running. The WAV take is the
// bus the speakers get: the audio thread pushes into a lock-free ring
// (WavRecorder.h) and `pumpRecording` drains it to disk once a frame,
// outside `stateMutex`. Both ask for the file name when the take ends, as
// the MIDI recorder does.

#include "MainWindow.h"

#include "AtomicFileReplace.h"
#include "BrowserFiles.h"
#include "AyMusicExport.h"
#include "CpuClock.h"
#include "EmulationController.h"
#include "Memory.h"
#include "Mockingboard.h"
#include "NativeFileDialog.h"
#include "ResourcePaths.h"
#include "SlotBus.h"
#include "WavRecorder.h"

#include "imgui.h"
#include "Utf8Path.h"

#include <algorithm>
#include <ctime>

namespace {

// 30 s of stereo at 44.1 kHz (10 MB): the UI drains every frame, but a
// native file dialog blocks the UI thread while the machine and the audio
// keep running, and an 8 s ring lost frames behind one left open (bug hunt
// 2026-11-19). The panel drains it before it opens a dialog of its own.
constexpr std::size_t kRingFrames = 30 * 44100;

// Where a file is written before it is handed over. On the desktop the
// user data folder (the dialog picks the real place); in the browser /tmp,
// in memory — not /persistent, which IDBFS would copy into IndexedDB on the
// next heartbeat — and the file then goes to the visitor as a download.
std::filesystem::path scratchFile(const std::string& name)
{
#ifdef __EMSCRIPTEN__
    return std::filesystem::path("/tmp") / name;
#else
    return pom2::userDataDir() / pom2::fsPath(name);
#endif
}

// The browser has no save dialog and its files live in memory: hand the
// file to the visitor as a download, then let it go. The desktop wrote it
// where the user asked: nothing to do. Returns the status to show.
std::string deliver(const std::string& path, const std::string& saved)
{
#ifdef __EMSCRIPTEN__
    std::string err;
    const std::string name = pom2::utf8(pom2::fsPath(path).filename());
    const bool ok = pom2::downloadBrowserFile(path, name, err);
    std::error_code ec;
    std::filesystem::remove(pom2::fsPath(path), ec);
    return ok ? "downloaded " + name : "download failed: " + err;
#else
    (void)path;
    return saved;
#endif
}

MockingboardCard* findMockingboard(Memory& mem, int wantSlot)
{
    auto& bus = mem.slotBus();
    if (wantSlot > 0)
        return dynamic_cast<MockingboardCard*>(bus.peripheral(wantSlot));
    for (int s = 0; s < SlotBus::kSlotCount; ++s)
        if (auto* mb = dynamic_cast<MockingboardCard*>(bus.peripheral(s))) return mb;
    return nullptr;
}

// The MIDI recorder's dialog, for another extension: a picked path, the
// user data folder when there is no dialog (in the browser, a scratch file
// `deliver` downloads), empty when cancelled.
std::string askSavePath(const char* title, const char* ext)
{
    char stamp[40];
    const std::time_t now = std::time(nullptr);
    std::strftime(stamp, sizeof stamp, "pom2-%Y%m%d-%H%M%S.", std::localtime(&now));
    const std::string name = std::string(stamp) + ext;
#ifdef __EMSCRIPTEN__
    (void)title;
    return pom2::utf8(scratchFile(name));
#endif
    std::string path;
    const auto r = pom2::nativeFileDialogAvailable()
        ? pom2::nativeFileDialog(true, title, ext, "", name, path)
        : pom2::FileDialogResult::Unavailable;
    if (r == pom2::FileDialogResult::Cancelled) return {};
    if (r == pom2::FileDialogResult::Unavailable) path = pom2::utf8(pom2::userDataDir() / pom2::fsPath(name));
    return pom2::withDefaultExtension(path, ext);
}

} // namespace

void MainWindow::pumpRecording()
{
    if (!wavRing_ || !wavWriter_) return;
    wavRing_->drainTo(*wavWriter_);
    // The ring stops accepting samples at the first buffer at a different
    // rate. Save the original-rate prefix under a timestamped name.
    if (controller && (wavRing_->sampleRateChanged() ||
                       controller->audio().getActualSampleRate() != wavWriter_->sampleRate())) {
        controller->audio().setCaptureRing(nullptr);
        wavRing_->drainTo(*wavWriter_);
        std::string why;
        char stamp[48];
        const std::time_t now = std::time(nullptr);
        std::strftime(stamp, sizeof stamp, "pom2-%Y%m%d-%H%M%S.wav", std::localtime(&now));
        std::filesystem::path kept = scratchFile(stamp);
        recordStatus_ = wavWriter_->closeNew(why, kept)
            ? deliver(pom2::utf8(kept), "the audio device changed rate: the take ended here and was kept as " +
                                       pom2::utf8(kept))
            : why;
        wavWriter_.reset();
        wavRing_.reset();
    }
}

// The browser build never tears its window down: desktop only, in effect.
void MainWindow::saveAudioTakesAtQuit()
{
    char stamp[40];
    const std::time_t now = std::time(nullptr);
    std::strftime(stamp, sizeof stamp, "pom2-%Y%m%d-%H%M%S", std::localtime(&now));
    if (wavRing_) {
        controller->audio().setCaptureRing(nullptr);   // no push in flight after this
        if (wavWriter_) wavRing_->drainTo(*wavWriter_);
        wavRing_.reset();
    }
    if (wavWriter_) {
        std::filesystem::path path = scratchFile(std::string(stamp) + ".wav");
        std::string why;
        if (wavWriter_->framesWritten() == 0) wavWriter_->discard();
        else if (wavWriter_->closeNew(why, path))      // never over another file
            pom2::log().info("Audio", "recording saved at quit: " + pom2::utf8(path));
        else pom2::log().error("Audio", "recording at quit: " + why);
        wavWriter_.reset();
    }
    if (ayCaptureSlot_ != 0) {
        auto st = controller->lockState();
        if (auto* mb = findMockingboard(st.memory(), ayCaptureSlot_); mb && mb->ayCaptureActive())
            ayTake_ = std::make_unique<pom2::aymusic::Capture>(mb->stopAyCapture());
        ayCaptureSlot_ = 0;
    }
    // As the .mid takes are (MainWindow::saveMidiTakeAtQuit): a free
    // numbered name in the user data folder, else in the system's temporary
    // folder, the one a quit can still count on. One name tried once used
    // to drop the capture when it was taken or the write failed (bug hunt
    // 2026-12-17).
    if (ayTake_ && !ayTake_->writes.empty()) {
        std::vector<uint8_t> bytes = pom2::aymusic::encodeVgm(*ayTake_);
        const char* ext = bytes.empty() ? ".ym" : ".vgm";
        if (bytes.empty()) bytes = pom2::aymusic::encodeYm5(*ayTake_, 0);
        std::filesystem::path written;
        std::string error, tmpError;
        bool saved = false;
        if (bytes.empty()) {
            error = "over the VGM and YM limits";
        } else {
            saved = pom2::writeNewFileUnderFreeName(scratchFile(stamp).parent_path(), stamp, ext,
                                                    bytes.data(), bytes.size(), written, error);
            if (!saved) {
                std::error_code tmpEc;
                const std::filesystem::path tmpDir = std::filesystem::temp_directory_path(tmpEc);
                if (tmpEc) tmpError = tmpEc.message();
                else saved = pom2::writeNewFileUnderFreeName(tmpDir, stamp, ext, bytes.data(),
                                                             bytes.size(), written, tmpError);
            }
        }
        if (saved)
            pom2::log().info("Audio", "music capture saved at quit: " + pom2::utf8(written));
        else
            pom2::log().error("Audio", "music capture not saved at quit: " + error +
                                           (tmpError.empty() ? std::string() : "; temporary folder: " + tmpError));
    }
    ayTake_.reset();
}

// A rebuild frees every card, the Mockingboard that stays in its slot
// included, and the take with it: move it out first, into the "stopped, not
// saved yet" state the Save buttons and the quit already handle. The caller
// holds stateMutex (it is not recursive: no lockState here).
void MainWindow::stopAyCaptureForRebuild(Memory& mem)
{
    if (ayCaptureSlot_ == 0) return;
    if (auto* mb = findMockingboard(mem, ayCaptureSlot_); mb && mb->ayCaptureActive() && !ayTake_) {
        ayTake_ = std::make_unique<pom2::aymusic::Capture>(mb->stopAyCapture());
        recordStatus_ = "the machine was rebuilt: the music capture stopped there (not saved yet)";
    }
    ayCaptureSlot_ = 0;
}

// A YM file holds ONE chip: encodeYm5(..., 0) keeps the first AY, and a
// tune whose voices sit on the second one came out silent with no word of
// it (bug hunt 2026-12-22). The VGM keeps both.
constexpr const char* kYmOneChip = "A YM file holds ONE chip: the first AY is saved.\n"
                                   "Save the .vgm to keep both AYs.";

void MainWindow::saveAyTake(bool vgm)
{
    if (!ayTake_) return;
    pumpRecording();   // a WAV take in progress, before a dialog blocks this thread
    const std::vector<uint8_t> bytes = vgm ? pom2::aymusic::encodeVgm(*ayTake_)
                                           : pom2::aymusic::encodeYm5(*ayTake_, 0);
    if (bytes.empty()) {
        recordStatus_ = vgm ? "Capture exceeds VGM timing or size limits"
                            : "Capture exceeds YM5 timing or size limits";
        return;
    }
    const std::string path = askSavePath(vgm ? "Save VGM" : "Save YM", vgm ? "vgm" : "ym");
    if (path.empty()) return;
    std::error_code ec;
    if (!pom2::writeFileAtomic(pom2::fsPath(path), bytes.data(), bytes.size(), ec)) {
        recordStatus_ = "cannot write " + path + ": " + ec.message();
        return;
    }
    recordStatus_ = deliver(path, "saved " + path + " (" + std::to_string(ayTake_->writes.size()) +
                                  " AY writes" + (vgm ? ")" : "; YM: the first AY only)"));
    ayTake_.reset();
}

void MainWindow::renderRecordingSection()
{
    if (!controller || !ImGui::CollapsingHeader("Recording (VGM / YM / WAV)")) return;

    // ── Mockingboard music ──────────────────────────────────────────────
    int slotPresent = 0;
    bool capturing = false;
    {
        auto st = controller->lockState();
        if (auto* mb = findMockingboard(st.memory(), ayCaptureSlot_)) {
            slotPresent = mb->getSlot();
            capturing = ayCaptureSlot_ != 0 && mb->ayCaptureActive();
        }
    }
    if (ayCaptureSlot_ != 0 && !capturing) {
        // The card went with a profile switch or a slot change.
        ayCaptureSlot_ = 0;
        recordStatus_ = "the Mockingboard was unplugged: the music capture is lost";
    }
    if (!slotPresent) {
        ImGui::TextDisabled("Music: no Mockingboard plugged");
    } else if (!capturing) {
        if (!ayTake_ && ImGui::Button("Record Mockingboard music")) {
            auto st = controller->lockState();
            if (auto* mb = findMockingboard(st.memory(), slotPresent)) {
                mb->startAyCapture(pom2VideoTiming(controller->getVideoStandard()).cyclesPerFrame);
                ayCaptureSlot_ = slotPresent;
                recordStatus_.clear();
            }
        }
        ImGui::SameLine();
        ImGui::TextDisabled("(slot %d)", slotPresent);
    } else {
        ImGui::TextColored(ImVec4(0.9f, 0.3f, 0.3f, 1.0f), "REC");
        ImGui::SameLine();
        ImGui::Text("AY music, slot %d", ayCaptureSlot_);
        const bool vgm = ImGui::Button("Stop and save .vgm…");
        ImGui::SameLine();
        const bool ym = ImGui::Button("Stop and save .ym…");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", kYmOneChip);
        ImGui::SameLine();
        const bool drop = ImGui::Button("Discard##ay");
        if (vgm || ym || drop) {
            {
                auto st = controller->lockState();
                if (auto* mb = findMockingboard(st.memory(), ayCaptureSlot_))
                    ayTake_ = std::make_unique<pom2::aymusic::Capture>(mb->stopAyCapture());
            }
            ayCaptureSlot_ = 0;
            if (drop) ayTake_.reset();
            else saveAyTake(vgm);
        }
    }
    // A take that was stopped and not saved (a Cancel, a full disk, a format
    // it does not fit) stays here until it is, or is discarded.
    if (ayTake_) {
        ImGui::Text("AY music, %zu writes, not saved", ayTake_->writes.size());
        const bool vgm = ImGui::Button("Save .vgm…");
        ImGui::SameLine();
        const bool ym = ImGui::Button("Save .ym…");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", kYmOneChip);
        ImGui::SameLine();
        if (ImGui::Button("Discard##aytake")) ayTake_.reset();
        else if (vgm || ym) saveAyTake(vgm);
    }

    // ── Mixed audio ─────────────────────────────────────────────────────
    if (!wavWriter_) {
        if (ImGui::Button("Record audio (.wav)")) {
            // Opened under a provisional name in the user data folder; the
            // real one is asked for when the take ends.
            auto writer = std::make_unique<pom2::WavFileWriter>();
            const auto provisional = scratchFile("pom2-recording.wav");
            std::string why;
            if (writer->open(provisional, controller->audio().getActualSampleRate(),
                             AudioDevice::kChannels, why)) {
                wavRing_ = std::make_unique<pom2::AudioCaptureRing>(kRingFrames, writer->sampleRate());
                wavWriter_ = std::move(writer);
                controller->audio().setCaptureRing(wavRing_.get());
                recordStatus_.clear();
            } else {
                recordStatus_ = why;
            }
        }
    } else if (pumpRecording(), !wavWriter_) {
        // The pump just ended the take (the device changed rate): its
        // status is shown below; nothing left to draw (round 2: this read
        // wavWriter_ after it had been reset).
    } else {
        // No ring: stopped, its dialog cancelled, and kept until it is saved
        // or discarded.
        if (wavRing_) ImGui::TextColored(ImVec4(0.9f, 0.3f, 0.3f, 1.0f), "REC");
        else ImGui::TextUnformatted("Not saved:");
        ImGui::SameLine();
        const double secs = static_cast<double>(wavWriter_->framesWritten()) /
                            static_cast<double>(std::max<uint32_t>(1, wavWriter_->sampleRate()));
        ImGui::Text("audio %.1f s", secs);
        if (const uint64_t lost = wavRing_ ? wavRing_->droppedFrames() : 0) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.2f, 1.0f), "(%llu frames dropped)",
                               static_cast<unsigned long long>(lost));
        }
        const bool save = ImGui::Button(wavRing_ ? "Stop and save .wav…" : "Save .wav…");
        ImGui::SameLine();
        const bool drop = ImGui::Button("Discard##wav");
        if (save || drop) {
            if (wavRing_) {
                controller->audio().setCaptureRing(nullptr);   // no push in flight after this
                wavRing_->drainTo(*wavWriter_);
                wavRing_.reset();
            }
            const std::string path = save ? askSavePath("Save WAV", "wav") : std::string();
            std::string why;
            if (!path.empty())
                recordStatus_ = wavWriter_->close(why, pom2::fsPath(path))
                                    ? deliver(path, "saved " + path) : why;
            if (drop) wavWriter_->discard();
            if (drop || !path.empty()) wavWriter_.reset();
        }
    }
    if (!recordStatus_.empty()) ImGui::TextWrapped("%s", recordStatus_.c_str());
    ImGui::TextDisabled("VGM keeps every AY write at its sample (both chips); YM is the first\n"
                        "chip, one frame a step. WAV is what the speakers get.");
}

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
#include "EmulationController.h"
#include "Memory.h"
#include "FilePathPicker.h"
#include "BrowserFiles.h"
#include "Keyboard.h"
#include "keyboard/NationalKeys.h"
#include "SessionMedia.h"
#include "DriveRackMount.h"
#include "MediaSource.h"
#include "PersistentFs.h"
#include "ResourcePaths.h"
#include "RomImport.h"
#include "romstatus/RomStatus_ImGui.h"
#include "Logger.h"
#include "Settings.h"
#include "Utf8Path.h"
#include "imgui.h"
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
// With a national set, its own characters keep their accent. Text that is not
// UTF-8 is Apple high-ASCII (Keyboard::pasteText): left alone.
std::string nationalPaste(const std::string& text, pom2::nationalkeys::Set set)
{
    return pom2::wellFormedUtf8(text) ? pom2::nationalkeys::pasteText(set, text) : text;
}
}  // namespace

void MainWindow::pasteFromClipboard()
{
    const char* clip = ImGui::GetClipboardText();
    if (!clip || !*clip) {
        tapeStatusMessage = "Paste: clipboard is empty";
        tapeStatusUntil   = lastFrameTime + 3.0;
        return;
    }
    std::string text = clip;
    if (pasteAutoUppercase) {
        for (char& c : text) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
    }
    // Say when the clipboard did not fit. pasteText caps at kPasteMaxChars
    // and the count alone does not read as a truncation — the file-paste path
    // has said "(file truncated)" all along, and a half-pasted BASIC listing
    // that stops mid-line with no word about why is a bug report waiting to
    // happen.
    // Asked of the paste itself (lastPasteFull), not by comparing counts: CR
    // LF and multi-byte characters make fewer characters than bytes.
    // Measured AFTER the push, against the FREE ROOM rather than the cap:
    // `Keyboard::pushChars` caps on the LIVE queue
    // (`kPasteMaxChars - (queue + keyReady)`), so while a long paste is still
    // draining — 4000 bytes in flight is ordinary for a BASIC listing at the
    // ROM's poll rate — a second Ctrl-V dropped most of its characters and
    // still reported "N chars queued" with no truncation note. The dropping
    // is the documented DoS guard; only the message was wrong.
    const size_t queued = controller->memory().pasteText(
        nationalPaste(text, pom2::nationalkeys::setFor(charRomLocale, activeProfile)));
    const bool truncated = controller->memory().lastPasteFull();
    char buf[128];
    std::snprintf(buf, sizeof(buf), "Paste: %zu chars queued from clipboard%s",
                  queued, truncated ? " (clipboard truncated)" : "");
    tapeStatusMessage = buf;
    tapeStatusUntil   = lastFrameTime + 4.0;
}

void MainWindow::pasteFromFile(const std::string& path)
{
    std::ifstream f(pom2::fsPath(path));
    if (!f) {
        tapeStatusMessage = "Paste: cannot open " + path;
        tapeStatusUntil   = lastFrameTime + 4.0;
        return;
    }
    std::string text;
    text.resize(Memory::kPasteMaxChars);
    f.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<size_t>(f.gcount()));
    const bool truncated = f.peek() != std::char_traits<char>::eof();
    // The cap can cut a multi-byte UTF-8 character in half, and pasteText
    // judges well-formedness for the whole buffer: one cut sequence turned
    // every "é" of a 4 KB file into Apple high-ASCII, "C)" (bug hunt
    // 2026-10-23). Back off to the last character boundary.
    if (truncated) pom2::trimUtf8Tail(text);
    if (pasteAutoUppercase) {
        for (char& c : text) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
    }
    const size_t queued = controller->memory().pasteText(
        nationalPaste(text, pom2::nationalkeys::setFor(charRomLocale, activeProfile)));
    // Two independent truncations: the file was longer than the cap (above),
    // or the live queue had no room for what we read (same reason as the
    // clipboard path). Either one has to be reported.
    const bool queueFull = controller->memory().lastPasteFull();
    char buf[160];
    std::snprintf(buf, sizeof(buf), "Paste: %zu chars%s from %s", queued,
                  (truncated || queueFull) ? " (truncated)" : "", path.c_str());
    tapeStatusMessage = buf;
    tapeStatusUntil   = lastFrameTime + 4.0;
}

void MainWindow::renderPasteFileDialog()
{
    if (showPasteFileDialog) {
        ImGui::OpenPopup("Paste from file");
        showPasteFileDialog = false;
    }
    if (ImGui::BeginPopupModal("Paste from file", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
#ifdef __EMSCRIPTEN__
        if (ImGui::Button("Choose text file..."))
            pom2::chooseBrowserFile(pom2::BrowserFileKind::Text);
        ImGui::TextUnformatted(pasteDialogPath.empty() ? "Choose an Applesoft listing or text file." : "Text file selected.");
        ImGui::TextUnformatted("Up to 4096 characters are queued; longer files report truncation.");
#else
        ImGui::TextUnformatted("Path to a text file (Applesoft listing, etc.)");
        pom2::filePathInput("##PastePath", pasteDialogPath);
        pom2::browseFilePath(false, "Paste from file", "txt,bas", pasteDialogPath);
#endif
        ImGui::Checkbox("Auto-uppercase", &pasteAutoUppercase);
        ImGui::Separator();
        if (ImGui::Button("Paste", ImVec2(120, 0))) {
            if (!pasteDialogPath.empty()) pasteFromFile(pasteDialogPath);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void MainWindow::onFileDrop(int count, const char** paths, bool atPointer)
{
    if (count <= 0 || !paths) return;
    // A recording of host input is played, not mounted.
    for (int i = 0; i < count; ++i)
        if (paths[i] && pom2::fsPath(paths[i]).extension() == ".pom2rec") {
            (void)playInputRecordingFile(paths[i]);
            return;
        }
    // An AY tune (.pt3/.vgm/.vgz/.ym) goes to Tools > AY Keyboard, which plays
    // it on its own chips: it is no disk, and nothing to mount or boot.
    if (routeAyTuneDrop(count, paths)) return;
    // A font (.ttf/.ttc/.otf/.bdf) goes to the Paint editor's Text tool; a
    // picture too, when dropped on that editor showing its Text tool.
    if (routePaintFontDrop(count, paths, atPointer)) return;
    // A .po/.hdv/.2mg dropped ON the ADTPro Server window is a volume to serve.
    if (routeAdtProDrop(count, paths, atPointer)) return;
    if (atPointer && window) {
        double x = 0, y = 0;
        glfwGetCursorPos(window, &x, &y);
        driveRackDropPosition_ = ImVec2(static_cast<float>(x), static_cast<float>(y));
        // The drive hits are gated on ImGui's hover, and ImGui learns the
        // pointer only from GLFW's cursor events — which an OS drag into an
        // unfocused window does not send. With a stale position no drive was
        // "hovered", the drop fell through to insert-AND-BOOT and rebooted
        // the machine. Feed the drop point, as the cursor callback would.
        ImGui::GetIO().AddMousePosEvent(driveRackDropPosition_.x,
                                        driveRackDropPosition_.y);
        driveRackPendingDrop_.clear();
        for (int i = 0; i < count; ++i) if (paths[i]) driveRackPendingDrop_.emplace_back(paths[i]);
        return; // Resolve against this frame's visible drive images, after rendering.
    }
    std::vector<std::string> notRoms;   // files of the drop no import recognised
    const auto importRoms = [&] {
        std::vector<std::filesystem::path> roms;
        for (int i = 0; i < count; ++i)
            if (paths[i] && pom2::romImportCandidate(pom2::fsPath(paths[i]))) roms.push_back(pom2::fsPath(paths[i]));
        if (roms.empty()) return false;
        const pom2::RomImportResult r = pom2::importRoms(roms, pom2::writableRomsDir());
        if (r.items.empty()) return false;
        pom2::markPersistentStateDirty();
        tapeStatusMessage = r.summary;
        tapeStatusUntil   = lastFrameTime + 8.0;
        // Built if it never was: its rescan calls romsMayHaveChanged.
        ensureRomStatusPanel().noteImport(r.summary);
        notRoms = r.unrecognised;
        return true;
    };
    // With no ROM loaded a disk only waits for one: take the ROMs dropped
    // beside it first, or they would be skipped with the rest.
    const bool romsTried = !romLoaded_;
    const bool romsImported = romsTried && importRoms();
    if (romsImported) startMachineAfterRomImport();   // the disk below then boots at once
    // Boot the first image whose extension/size we recognise; skip the
    // rest (a single Apple II has one boot path). insertAndBootImage takes
    // the state lock itself and must run on the UI thread — the GLFW drop
    // callback fires inside glfwPollEvents(), which the render loop drives,
    // so we are on that thread here.
    // The first archive that would not open, and why: a .gz that failed its
    // CRC used to fall through to the ROM import and be refused as "not a
    // disk image ... or one inside a .zip or a .gz", the reason lost.
    std::string archivePath, archiveError;
    for (int i = 0; i < count; ++i) {
        if (!paths[i]) continue;
        const std::string path = paths[i];
        // A .zip may be a disk (POM2 opens it) or a MAME romset (the ROM
        // import below): a zip holding no disk image falls through.
        if (pom2::needsMediaResolve(path)) {
            const auto got = pom2::resolveMediaSource(path, pom2::mediaCacheDir());
            if (!got.ok) {
                if (archiveError.empty()) { archivePath = path; archiveError = got.error; }
                pom2::log().info("Drop", path + ": not opened as a disk: " + got.error);
                continue;
            }
        } else if (classifyDiskForSlot(path) == DiskSlotClass::Unknown) {
            continue;
        }
        std::string err;
        if (insertAndBootImage(path, err)) {
            tapeStatusMessage = "Dropped + booted: " +
                pom2::utf8(pom2::fsPath(path).filename());
            if (romsImported) show(pom2::PanelId::Welcome) = false;   // as bootDiskThatWaited
            pom2::log().info("Drop", "booted dropped image: " + path);
        } else if (!romLoaded_ && diskWaitingForRom_.source() == path) {
            // Held, not refused: the empty screen and the offer name it.
            tapeStatusMessage = pom2::mediaDisplayName(path) + " starts once the ROM is installed.";
            pom2::log().info("Drop", "dropped image waits for a ROM: " + path);
        } else {
            tapeStatusMessage = "Drop failed: " + err;
            pom2::log().warn("Drop", "dropped image rejected: " + err);
            showDiskRefusal(path, err);
        }
        tapeStatusUntil = lastFrameTime + 4.0;
        return;
    }
    // No disk image. The most common other drop is a ROM dump or a MAME
    // romset .zip: identify it by content and install it under the name
    // POM2 probes (RomImport.h) — a file that matches no catalogued dump is
    // left alone and falls through to the refusal below.
    if (romsImported || (!romsTried && importRoms())) {
        // A damaged archive beside the ROMs is a disk the user wanted; one
        // the import read is a romset.
        const std::string bad = pom2::utf8(pom2::fsPath(archivePath).filename());
        for (const std::string& n : notRoms)
            if (!bad.empty() && n.rfind(bad, 0) == 0) {
                showDiskRefusal(archivePath, pom2::explainMediaSourceRefusal(archivePath, archiveError));
                break;
            }
        return;
    }
    // Nothing usable in the drop — tell the user rather than silently
    // ignoring it, and say why in the dialog every refusal uses.
    tapeStatusMessage =
        "Dropped file is neither a disk image "
        "(.dsk/.do/.d13/.po/.nib/.nb2/.woz/.moof/.hdv/.2mg/.2img/.image) nor a known ROM dump";
    tapeStatusUntil = lastFrameTime + 4.0;
    if (!archiveError.empty()) {
        tapeStatusMessage = "Drop failed: " + archiveError;
        showDiskRefusal(archivePath, pom2::explainMediaSourceRefusal(archivePath, archiveError));
        return;
    }
    for (int i = 0; i < count; ++i)
        if (paths[i]) { showDiskRefusal(paths[i], pom2::explainUnknownDisk(paths[i])); break; }
}

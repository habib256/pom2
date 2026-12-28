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
#include "AtomicFileReplace.h"
#include "FilePathPicker.h"
#include "ImageWriter.h"
#include "Logger.h"
#include "PrinterCard.h"
#include "PrinterCoordinator.h"
#include "PrinterMechanism.h"
#include "PrinterScreenDump.h"
#include "ResourcePaths.h"
#include "Utf8Path.h"
#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

void MainWindow::renderPrinterPanelWindow()
{
    if (!show(pom2::PanelId::Printer)) return;
    // One acquisition for the whole panel: plugged state, slot, byte count,
    // truncation flag and the spool text. This used to read the spool through
    // a bare alias while the CPU thread appended to it — the comment below
    // claimed the lock was held everywhere it was touched, and it was not.
    const auto printerPanel =
        printerCoordinator_->capturePrinterPanel(*controller);
    if (!printerPanel.plugged) return;

    ImGui::SetNextWindowSize(ImVec2(560, 420), ImGuiCond_FirstUseEver);
    const std::string title = "Parallel printer (slot " +
        std::to_string(printerPanel.slot) + ")###printerPanel";
    if (!ImGui::Begin(title.c_str(), &show(pom2::PanelId::Printer))) {
        ImGui::End();
        return;
    }

    const size_t nBytes = printerPanel.bytesWritten;
    ImGui::Text("Spool: %zu byte%s", nBytes, nBytes == 1 ? "" : "s");
    ImGui::SameLine();
    ImGui::TextDisabled("— PR#%d from BASIC sends output here",
                        printerPanel.slot);
    if (printerPanel.spoolTruncated) {
        ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.2f, 1.0f),
            "Preview/save retains only the newest %zu bytes; older output "
            "was already streamed to the virtual printer.",
            PrinterCard::kMaxSpoolBytes);
    }

    ImGui::Separator();

    // Auto-suggest a timestamped path on first open so the user can hit
    // Save without typing anything. printerSavePath persists across saves
    // within a session — the user can edit it freely.
    if (printerSavePath.empty()) {
        const std::time_t t = std::time(nullptr);
        // localtime_r, not localtime: the latter hands back a shared static
        // `tm`, and ClockCard converts times of its own on the CPU thread (a
        // ProDOS timestamp under stateMutex). Same split as NoSlotClock.
        std::tm tm{};
#if defined(_WIN32)
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
        printerSavePath = pom2::utf8(pom2::userDataDir() / "printouts" /
                           pom2::fsPath(std::string("spool-") + stamp + ".txt"));
    }

#ifdef __EMSCRIPTEN__
    char buf[512];
    std::snprintf(buf, sizeof(buf), "%s", printerSavePath.c_str());
    // No persistent host filesystem in the browser build: a "Save as .txt"
    // would land in MEMFS and vanish on reload: this panel is not wired to the
    // browser download (BrowserFiles.h). Grey
    // the controls out — the live spool preview below still works (PR#n
    // output is captured), and "Clear spool" still resets the buffer.
    ImGui::BeginDisabled();
    ImGui::SetNextItemWidth(-110);
    ImGui::InputText("##printerPath", buf, sizeof(buf));
    ImGui::SameLine();
    ImGui::Button("Save as .txt", ImVec2(100, 0));
    ImGui::EndDisabled();
    ImGui::TextDisabled("Saving to a file is unavailable in the browser build.");
#else
    ImGui::SetNextItemWidth(pom2::nativeFileDialogAvailable() ? -210 : -110);
    pom2::filePathInput("##printerPath", printerSavePath);
    pom2::browseFilePath(true, "Save printer spool", "txt", printerSavePath);
    ImGui::SameLine();
    if (ImGui::Button("Save as .txt", ImVec2(100, 0))) {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path p = pom2::fsPath(printerSavePath);
        if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
        // Unique per process AND per call, then scrutinised: a fixed
        // `<target>.pom2tmp` is the name every POM2 instance derives, and a
        // symlink or hard link planted there redirects this trunc onto
        // whatever it points at. Same discipline as every other write-back
        // (AtomicFileReplace.h) — this was the last caller skipping it.
        const fs::path tmp = pom2::tempSiblingPath(p);
        std::error_code prepEc;
        const bool tmpUsable = pom2::prepareTempPath(tmp, prepEc);
        std::error_code permEc;
        const fs::perms oldPerms = fs::status(p, permEc).permissions();
        const bool havePerms = !permEc;
        std::ofstream out;
        if (tmpUsable)
            out.open(tmp, std::ios::binary | std::ios::trunc);
        if (!tmpUsable) {
            printerLastSaveStatus = "Save failed: temp path unusable " +
                                    pom2::utf8(tmp) + ": " + prepEc.message();
        } else if (!out) {
            printerLastSaveStatus = "Save failed: cannot open " +
                                    pom2::utf8(p);
        } else {
            const std::string& text = printerPanel.spoolText;
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
            out.flush();
            out.close();
            if (!out) {
                printerLastSaveStatus = "Save failed: short write to " +
                                        pom2::utf8(tmp);
                fs::remove(tmp, ec);
            } else {
                if (havePerms) {
                    fs::permissions(tmp, oldPerms, ec);
                    ec.clear();
                }
                if (!pom2::replaceFileAtomic(tmp, p, ec)) {
                    printerLastSaveStatus = "Save failed: cannot replace " +
                                            pom2::utf8(p) + ": " + ec.message();
                    fs::remove(tmp, ec);
                } else {
                    printerLastSaveStatus = "Saved " +
                        std::to_string(text.size()) + " bytes → " + pom2::utf8(p);
                }
            }
        }
    }

    if (!printerLastSaveStatus.empty()) {
        ImGui::TextDisabled("%s", printerLastSaveStatus.c_str());
    }
#endif

    if (ImGui::Button("Clear spool")) {
        printerCoordinator_->clearPrinterPanelSpool(*controller,
                                                    printerPanel.slot);
        printerLastSaveStatus.clear();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(host-side buffer only — does NOT touch the Apple II)");

    ImGui::Separator();
    ImGui::TextDisabled("Preview (high bit stripped, CR → LF):");

    // Taken with the rest of the panel state, under one lock.
    const std::string& preview = printerPanel.spoolText;
    ImGui::BeginChild("##printerPreview", ImVec2(0, 0), true,
                      ImGuiWindowFlags_HorizontalScrollbar);
    if (preview.empty()) {
        ImGui::TextDisabled("(empty — try `PR#%d : PRINT \"HELLO\"` from BASIC)",
                            printerPanel.slot);
    } else {
        ImGui::TextUnformatted(preview.data(),
                               preview.data() + preview.size());
    }
    ImGui::EndChild();

    ImGui::End();
}

void MainWindow::dumpScreenToPrinter()
{
    if (!imageWriter) return;

    // Snapshot the framebuffer under BOTH locks, exactly as saveScreenshot
    // does — `pixels()` can lazily run the composite demod, which writes
    // frame80 and races the AI control server's /screen handler otherwise.
    // Lock order stateMutex → demodMutex, never the other way.
    int w = 0, h = 0;
    std::vector<uint32_t> px;
    {
        std::lock_guard<pom2::StateMutex> lk(controller->stateMutex());
        std::lock_guard<std::mutex> demodLk(display->demodMutex());
        w = display->width();
        h = display->height();
        if (w > 0 && h > 0) {
            const uint32_t* src = display->pixels();
            px.assign(src, src + static_cast<size_t>(w) * h);
        }
    }
    if (px.empty()) return;

    // The dump goes in as BYTES, through the printer's own ESC G parser —
    // never painted onto the page. So it obeys the ribbon, the pacing and the
    // paper, lands in the tray and the PDF export, and cannot drift from what
    // a period driver would have produced. See PrinterScreenDump.h.
    // Each head has its own graphics grammar, so the dump has to be built
    // for the one actually fitted — the Epson wants ESC * with a binary count
    // and bit 7 as the top dot, the C. Itoh family ESC G with four ASCII
    // digits and bit 0.
    pom2::PrinterMechanism* mech = printerCoordinator_->mechanism();
    if (!mech) return;
    std::vector<uint8_t> stream;
    auto printerLock = mech->lock();
    const pom2::IwModelProfile head = imageWriter->modelProfile();
    if (head.lineage == pom2::IwLineage::EscP) {
        // ...and within the Epson lineage, `ESC *` is FX-generation. An
        // MX-80 has only `ESC K` and `ESC L`, and would print an `ESC *` dump's data
        // bytes as text.
        const auto cmd = (head.escPFeatures & pom2::kEscPGraphicsStar)
                             ? pom2::EpsonDumpCmd::Star72
                             : pom2::EpsonDumpCmd::K60;
        const auto f = pom2::fitScreenDump(px.data(), w, h,
            cmd == pom2::EpsonDumpCmd::K60 ? pom2::DumpHead::EpsonK60 : pom2::DumpHead::EpsonStar);
        pom2::buildScreenDumpEpson(f.px.data(), f.w, f.h, f.w,
                                   printerDumpOptions_, stream, cmd);
    } else if (head.lineage != pom2::IwLineage::CItoh) {
        // The Diablo 630 and PostScript heads have no bit-image grammar to
        // build a dump in. An ImageWriter stream fed to them printed its
        // digits and column bytes as text, ejected a sheet per $0C byte into
        // the history, and left a top margin ~4" down for the next job
        // (Diablo `ESC T` per band; bug hunt 2026-11-07).
        tapeStatusMessage = "Print screen: this printer head has no graphics mode";
        tapeStatusUntil = lastFrameTime + 4.0;
        return;
    } else {
        // Put the pitch back once the picture is out: the dump selects its
        // own for the graphics density, and pitch persists into the next job.
        pom2::ScreenDumpOptions opts = printerDumpOptions_;
        opts.restorePitch = static_cast<uint8_t>(imageWriter->pitchCommand());
        opts.restoreSpacing144 = imageWriter->lineSpacing144();
        opts.restoreReverse = imageWriter->reverseFeed();
        opts.restoreLeftColumn = imageWriter->leftMarginColumn();
        const auto model = imageWriter->model();
        const auto dumpHead = model == pom2::IwModel::Prowriter8510A || model == pom2::IwModel::NecPc8023A
            ? pom2::DumpHead::Prowriter : pom2::DumpHead::ImageWriter;
        const auto f = pom2::fitScreenDump(px.data(), w, h, dumpHead);
        pom2::buildScreenDumpImageWriter(f.px.data(), f.w, f.h, f.w, opts, stream, dumpHead);
    }
    printerLock.unlock();
    if (stream.empty()) return;

    // Into the mechanism at the machine's now, as a card's bytes would be:
    // the dump prints at the head's speed in the machine's time like any job.
    {
        auto st = controller->lockState();
        mech->queueHostBytes(st.memory(), stream.data(), stream.size());
    }
    show(pom2::PanelId::ImageWriter) = true;  // the user asked to print; show the paper
}

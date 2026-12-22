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
#include "FilePathPicker.h"
#include "GrapplerCard.h"
#include "ImageWriter.h"
#include "Logger.h"
#include "PrinterCoordinator.h"
#include "PrinterHistory.h"
#include "PrinterMechanism.h"
#include "PrinterSoundDevice.h"
#include "ResourcePaths.h"
#include "Utf8Path.h"
#include "imagewriter/ImageWriter_ImGui.h"
#include "imgui.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

void MainWindow::pumpPostScript(const std::vector<uint8_t>& fresh)
{
    // Ask the interpreter for exactly the sheet the tray holds, so the page
    // that comes back blits 1:1 with no scaling.
    // Alongside the printouts, not in the system temp dir: the files are
    // the user's own job, they are removed as soon as the render is done,
    // and a scratch path inside POM2's own data dir is one the user can
    // find if an interpreter ever leaves something behind.
    postScriptSpooler_.setScratchDir(
        pom2::utf8(pom2::userDataDir() / "printouts" / "spool"));
    pom2::PrinterMechanism* mech = printerCoordinator_->mechanism();
    if (!mech) return;
    double machineNow = 0.0;
    {
        // The paper is the mechanism's, which the CPU thread advances: read
        // it under the printer's own lock (PrinterMechanism.h).
        auto lk = mech->lock();
        machineNow = mech->machineSeconds();
        postScriptSpooler_.setPageGeometry(imageWriter->currentPage().dpi,
                                           imageWriter->paperWidthIn(),
                                           imageWriter->paperLengthIn());
    }

    if (!fresh.empty()) {
        postScriptSpooler_.feed(fresh.data(), fresh.size());
        postScriptIdle_ = machineNow;
    } else if (postScriptSpooler_.pendingBytes() > 0 &&
               !postScriptSpooler_.busy()) {
        // A driver that ends its job by simply stopping. A serial line has no
        // end-of-file to notice, so the idle IS the signal — the machine's
        // idle: a pause or a breakpoint in mid-job cut it in two.
        if (machineNow - postScriptIdle_ >= kPostScriptIdleFlush) {
            postScriptIdle_ = machineNow;
            postScriptSpooler_.flushNow();
        }
    }

    pom2::PsRenderResult page;
    if (postScriptSpooler_.takeResult(page)) {
        if (page.ok) {
            // `showpage` is what finished this sheet, so eject it — that is
            // what puts it on the completed stack, into the PDF export and
            // into the print history, exactly like a form feed does for the
            // matrix heads. The lock is taken per sheet and the history
            // stores it after: a job of 65 sheets queued under one lock
            // passed PrinterHistory::kMaxQueued and lost its first page
            // (bug hunt 2026-12-09, round 2).
            const auto archiveRenderedPage = [&](const auto& rendered) {
                {
                    auto lk = mech->lock();
                    if (!imageWriter->adoptRenderedPage(rendered.gray.data(), rendered.w, rendered.h))
                        return;
                    imageWriter->ejectRenderedPage();
                    archiveNewPrinterPages();
                }
                commitPrinterArchive();
            };
            archiveRenderedPage(page);
            // …and a job may have said `showpage` more than once. Every
            // further sheet the interpreter drew gets the same treatment,
            // in order, so a multi-page document arrives whole instead of
            // as its first page plus a note. Each one is archived as it is
            // ejected: a job of up to 65 sheets would otherwise push all but
            // the last 32 off the page stack before the next frame's archive
            // pass saw them (bug hunt 2026-10-23).
            for (const auto& extra : page.more) archiveRenderedPage(extra);
            if (page.extraPages > 0) {
                tapeStatusMessage =
                    "LaserWriter: printed " +
                    std::to_string(page.extraPages + 1) + " pages";
                tapeStatusUntil = lastFrameTime + 6.0;
            }
        } else {
            tapeStatusMessage = "LaserWriter: " + page.error;
            tapeStatusUntil   = lastFrameTime + 8.0;
            pom2::log().warn("LaserWriter", page.error);
        }
    }
    commitPrinterArchive();      // the history's file work, the lock released

}

void MainWindow::pumpImageWriter()
{
    // The printer is downstream of the interface card, and since 2026-11-30
    // it runs on the MACHINE's time (PrinterMechanism.h): the CPU thread
    // hands it every byte the cards spool and advances its carriage and
    // platen by the beam's cycles, so it prints k times faster at xk, slows
    // in slow motion, stops while the machine is paused and ignores an
    // accelerator — and the BUSY / ACK a back-pressured guest polls drops at
    // the same emulated instant at any pacing. Until then this function fed
    // it and ticked it by ImGui's DeltaTime ("the guest can be paused,
    // turbo'd or rewound — the paper still moves at 250 cps"), which is the
    // host's time. What is left here is the host side: the sheets go to the
    // history, the trace to its file, the LaserWriter's PostScript to its
    // interpreter. Cheap enough to run unconditionally (the panel need not be
    // open — a printout should be waiting when the user opens the tray).
    if (!imageWriter) return;
    pom2::PrinterMechanism* mech = printerCoordinator_->mechanism();
    if (!mech) return;
    mech->setBackPressure(printerBackPressure);
    std::vector<uint8_t> fresh;
    bool postScript = false;
    {
        auto lk = mech->lock();
        archiveNewPrinterPages();
        imageWriter->flushTrace();
        postScript = imageWriter->modelProfile().lineage == pom2::IwLineage::PostScript;
        fresh = mech->takePostScript();
    }
    commitPrinterArchive();      // the history's file work, the lock released
    // The LaserWriter's PostScript mode forks the stream at the mechanism:
    // there is no parser to route to, the job goes to an external
    // interpreter, and the finished page comes back as a raster.
    if (postScript || !fresh.empty()) pumpPostScript(fresh);
}

namespace {
/// The stored page the printer panel asked to see, decoded with the
/// printer's lock released (renderImageWriterWindow). One window, one
/// panel: a file-scope cache.
struct HistoryPreview {
    enum State { Empty, Wanted, Ready, Failed };
    std::string          file;
    State                state = Empty;
    std::vector<uint8_t> rgba;
    int                  w = 0, h = 0;
};
HistoryPreview historyPreview;
} // namespace

void MainWindow::renderImageWriterWindow()
{
    if (!show(pom2::PanelId::ImageWriter) || !imageWriter || !imageWriterPanel) return;

    pom2::ImageWriter_ImGui::HostInfo host;
    int deferredCardDip = -1;
    std::string deferredErase;    // the history's file work, the lock released
    bool deferredClear = false;

    // There is one ImageWriter and up to three things that can feed it, so
    // pumpImageWriter() arbitrates: parallel cards outrank the SSC tap,
    // and PrinterCard outranks Grappler+. Slot Config lets a PrinterCard
    // and a Grappler+ coexist (different catalog keys, so its duplicate
    // check does not object), and the loser then feeds nothing at all —
    // silently, with paper that just stays blank. Name the losers.
    // The coordinator arbitrates and reports BOTH which source won and which
    // plugged sources are therefore feeding nothing — including the FujiNet
    // printer unit, which the hand-rolled list here never named, so a
    // FujiNet-only setup showed an unconnected printer instead of its source.
    const auto printerHost = printerCoordinator_->captureHost(*controller);
    const std::vector<std::string>& ignored = printerHost.ignoredSources;

    using SourceKind = pom2::PrinterCoordinator::SourceKind;
    host.haveSource = printerHost.source != SourceKind::None;
    switch (printerHost.source) {
        case SourceKind::PrinterCard:
            host.sourceLabel = "fed by Printer card, slot " +
                               std::to_string(printerHost.sourceSlot);
            break;
        case SourceKind::Grappler:
            host.sourceLabel = "fed by Grappler+, slot " +
                               std::to_string(printerHost.sourceSlot);
            break;
        case SourceKind::FujiNet:
            host.sourceLabel = "fed by FujiNet printer unit, slot " +
                               std::to_string(printerHost.sourceSlot);
            break;
        case SourceKind::Parallel:
            host.sourceLabel = "fed by parallel card, slot " +
                               std::to_string(printerHost.sourceSlot);
            break;
        case SourceKind::SuperSerial:
            host.sourceLabel = "fed by Super Serial (printer port), slot " +
                               std::to_string(printerHost.sourceSlot);
            break;
        case SourceKind::Serial6850:
            host.sourceLabel = "fed by CCS 7710 serial, slot " +
                               std::to_string(printerHost.sourceSlot);
            break;
        case SourceKind::None:
            break;
    }

    if (printerHost.grapplerPlugged) {
        // The Grappler's S1 printer-type switches decide which dialect of
        // escape codes its firmware emits — an Epson-configured card feeds
        // this ImageWriter Epson graphics commands, which come out as
        // noise. Surface it where the damage shows up.
        using PT = GrapplerCard::PrinterType;
        for (int i = 0; i <= 7; ++i) {   // all eight S1:2-4 settings
            const auto t = static_cast<PT>(i);
            host.cardDipOptions.push_back(
                { GrapplerCard::printerTypeName(t), i });
        }
        host.cardDipValue = printerHost.grapplerPrinterType;
        host.cardDipRecommended = static_cast<int>(PT::AppleDotMatrix);
        host.backPressure = printerBackPressure;
        host.onBackPressureChanged = [this](bool v) {
            printerBackPressure = v;
            if (auto* m = printerCoordinator_->mechanism()) m->setBackPressure(v);
        };
        // Applied after the panel, once the printer's lock is released: it
        // takes the machine's, and the order is machine -> printer, never
        // the reverse (PrinterMechanism.h). It re-resolves the card under
        // that lock before writing — the slot can have been rebuilt.
        host.onCardDipChanged = [&deferredCardDip](int v) { deferredCardDip = v; };
    }

    if (host.haveSource && !ignored.empty()) {
        host.sourceLabel += "  (not feeding: ";
        for (size_t i = 0; i < ignored.size(); ++i)
            host.sourceLabel += (i ? ", " : "") + ignored[i];
        host.sourceLabel += ")";
    }
    host.saveDir = pom2::utf8(pom2::userDataDir() / "printouts");

    // ── Print history (printer plan phase E) ─────────────────────────────
    // The panel lists and asks; the store stays here. Rebuilt each frame,
    // which is cheap — it is a few dozen rows of already-loaded metadata.
    if (printerHistory && printerHistory->isOpen()) {
        std::string writeErr;
        if (!printerHistory->pollWriteFailures(writeErr))
            pom2::log().warn("PrinterHistory", writeErr);
        host.historyDir = printerHistory->dir();
        host.history.reserve(printerHistory->size());
        for (const auto& p : printerHistory->pages()) {
            pom2::ImageWriter_ImGui::HostInfo::HistoryRow row;
            row.file    = p.file;
            row.savedAt = p.savedAt;
            row.printer = pom2::ImageWriter::modelName(
                static_cast<pom2::IwModel>(p.model));
            row.ribbon  = pom2::ImageWriter::ribbonName(
                static_cast<pom2::ImageWriter::Ribbon>(p.ribbon));
            row.job     = p.job;
            row.w       = p.w;
            row.h       = p.h;
            row.paperW  = p.paperW;
            row.paperL  = p.paperL;
            host.history.push_back(std::move(row));
        }
        // The history's file work — a PNG decode, an erase, a clear — runs
        // AFTER the printer's lock is released (below): the CPU thread waits
        // on that lock at its next strobe with the machine's lock held (bug
        // hunt 2026-12-09). The preview is decoded once and handed over on
        // the next frame; the panel waits for it (w = -1).
        host.loadHistoryPage = [](const std::string& file, std::vector<uint8_t>& rgba,
                                  int& w, int& h) {
            if (historyPreview.file == file && historyPreview.state != HistoryPreview::Wanted) {
                if (historyPreview.state == HistoryPreview::Failed) {
                    historyPreview = {};       // one-shot: the next click decodes again
                    w = 0;
                    return false;
                }
                rgba = historyPreview.rgba; w = historyPreview.w; h = historyPreview.h;
                return true;
            }
            historyPreview = {};
            historyPreview.file = file;
            historyPreview.state = HistoryPreview::Wanted;
            w = -1;
            return false;
        };
        host.onDeleteHistoryPage = [&deferredErase](const std::string& file) { deferredErase = file; };
        host.onClearHistory = [&deferredClear]() { deferredClear = true; };
    }
#ifdef __EMSCRIPTEN__
    host.canSaveFiles = false;   // MEMFS writes vanish on reload
#endif

    {
        // The paper is the mechanism's, advanced by the CPU thread: the panel
        // draws and edits it under the printer's lock (PrinterMechanism.h).
        // Nothing in the panel takes the machine's lock (see above).
        std::unique_lock<std::mutex> lk;
        if (auto* m = printerCoordinator_->mechanism()) lk = m->lock();
        imageWriterPanel->render(&show(pom2::PanelId::ImageWriter), *imageWriter, host);
    }
    // The dialog and the file work of a Save button, the printer's lock
    // released: the sheets were copied under it.
    imageWriterPanel->runPendingSave([](const char* title, const char* extension, std::string& path) {
        return pom2::pickFilePath(true, title, extension, path) != pom2::FileDialogResult::Cancelled;
    });
    // The history's file work, the printer's lock released.
    if (printerHistory && printerHistory->isOpen()) {
        std::string err;
        if (!deferredErase.empty()) {
            for (const auto& p : printerHistory->pages())
                if (p.file == deferredErase) {
                    if (!printerHistory->erase(p, err)) pom2::log().warn("PrinterHistory", err);
                    break;
                }
            if (historyPreview.file == deferredErase) historyPreview = {};
        }
        if (deferredClear) {
            if (!printerHistory->clear(err)) pom2::log().warn("PrinterHistory", err);
            historyPreview = {};
        }
        if (historyPreview.state == HistoryPreview::Wanted) {
            historyPreview.state = HistoryPreview::Failed;
            for (const auto& p : printerHistory->pages())
                if (p.file == historyPreview.file) {
                    if (printerHistory->loadRgba(p, historyPreview.rgba, historyPreview.w,
                                                 historyPreview.h, err))
                        historyPreview.state = HistoryPreview::Ready;
                    break;
                }
        }
    }
    if (deferredCardDip >= 0)
        printerCoordinator_->setGrapplerPrinterType(*controller, deferredCardDip);
}

// The caller holds the printer's lock (PrinterMechanism::lock): the sheets
// are ejected by the mechanism on the CPU thread.
void MainWindow::archiveNewPrinterPages()
{
    // Under the printer's lock: copy what was ejected, nothing more. The
    // history's file work is commitPrinterArchive's, with the lock released
    // (bug hunt 2026-12-09: it held the lock the CPU thread waits on).
    if (!imageWriter || !printerHistory || !printerHistory->isOpen()) return;

    const uint64_t ejected = static_cast<uint64_t>(imageWriter->sheetsEjected());
    if (ejected <= printerArchivedSheets_) return;

    // Which of those sheets are still on the stack: the ones whose ejection
    // serial is past the last one archived. The stack is capped and drops
    // blank sheets first, so it is no longer the last N ejected — taking
    // the last `missed` positions stored sheets already archived a second
    // time (bug hunt 2026-12-09). What is not found fell off the stack.
    const uint64_t missed = ejected - printerArchivedSheets_;
    uint64_t found = 0;
    for (size_t i = 0; i < imageWriter->completedPageCount(); ++i) {
        const pom2::ImageWriter::Page& page = imageWriter->completedPage(i);
        if (page.serial < printerArchivedSheets_) continue;
        ++found;
        // A sheet with nothing on it is not a printout. Archived, 200 form
        // feeds from the guest (`ESC H 0144`, `ESC R 999 FF`: 12 bytes, under
        // a second at Instant) evicted every real page of the durable
        // history (bug hunt 2026-11-18).
        if (page.blank) continue;
        if (!printerHistory->queuePage(page,
                                       static_cast<int>(imageWriter->model()),
                                       static_cast<int>(imageWriter->ribbon()),
                                       imageWriter->paperWidthIn(),
                                       imageWriter->paperLengthIn()))
            pom2::log().warn("PrinterHistory", "the history could not keep up: the oldest "
                             "sheet waiting to be stored was dropped");
    }
    if (found < missed) {
        pom2::log().warn("PrinterHistory",
            "archived " + std::to_string(found) + " of " +
            std::to_string(missed) + " ejected sheets — the rest had already "
            "fallen off the printer's page stack");
    }
    // Every reachable sheet is copied: a store that fails keeps its copies
    // queued (PrinterHistory::addQueued), not the printer's stack.
    printerArchivedSheets_ = ejected;
}

void MainWindow::commitPrinterArchive()
{
    if (!printerHistory || !printerHistory->isOpen() || printerHistory->queuedPages() == 0) return;
    // A store that refuses (directory unwritable, disk full) was retried on
    // every frame: an index read, a directory scan and a log line 60 times a
    // second, on the UI thread, until restart (bug hunt 2026-11-18). Once a
    // second, and one warning per run of failures.
    using Clock = std::chrono::steady_clock;
    if (printerArchiveRetry_ && Clock::now() < *printerArchiveRetry_) return;
    std::string err;
    if (!printerHistory->addQueued(err)) {
        if (!printerArchiveRetry_)
            pom2::log().warn("PrinterHistory", err + " (retrying every second)");
        printerArchiveRetry_ = Clock::now() + std::chrono::seconds(1);
        return;
    }
    printerArchiveRetry_.reset();
}

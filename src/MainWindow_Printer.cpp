// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// ImageWriter setup and final page archival. MainWindow_Session.cpp
// persists printer settings after the mechanism has been detached.

#include "MainWindow.h"

#include "EmulationController.h"
#include "ImageWriter.h"
#include "imagewriter/ImageWriter_ImGui.h"
#include "Logger.h"
#include "PrinterCoordinator.h"
#include "PrinterHistory.h"
#include "PrinterMechanism.h"
#include "PrinterSoundDevice.h"
#include "ResourcePaths.h"
#include "Settings.h"
#include "Utf8Path.h"

#include <algorithm>
#include <string>

void MainWindow::restorePrinterSettings()
{
    // Paper + raster density survive a restart; the printed sheets
    // themselves deliberately do not (they are output, like the spool).
    {
        const int paper = settings->getInt("imagewriter_paper", 0);
        if (paper > 0 && paper < static_cast<int>(
                            pom2::ImageWriter::PaperSize::Count))
            imageWriter->setPaperSize(
                static_cast<pom2::ImageWriter::PaperSize>(paper));
        // Mechanical sound. Its LEVELS come from
        // `audioCoordinator_->restore()` further up (volume, mute and —
        // new — the pan that persist() had always written and nobody
        // read). Only the WIRING is done here; the audio-source
        // REGISTRATION lives at the end of plugSlotsFromSettings()
        // instead, because both slot-rebuild paths (profile switch, Slot
        // Config "Apply") call unregisterAllAudioSources() and then only
        // re-register card-owned sources. Registering here meant the
        // printer went permanently silent after the first profile switch
        // — including the one the constructor itself performs when the
        // saved profile differs from the ROM auto-probe.
        imageWriter->setSoundSink(printerSound.get());

        // Durable printouts, alongside the spool and trace files POM2
        // already writes there.
        {
            std::string herr;
            const auto historyDir = pom2::userDataDir() / "printouts" / "history";
            if (!printerHistory->open(pom2::utf8(historyDir), herr))
                pom2::log().warn("PrinterHistory", herr);
        }

        imageWriter->setModel(static_cast<pom2::IwModel>(
            std::clamp(settings->getInt("imagewriter_model", 0), 0,
                       static_cast<int>(pom2::IwModel::Count) - 1)));
        imageWriter->setDpi(settings->getInt("imagewriter_dpi",
                                             imageWriter->dpi()));
        // Line-feed-after-CR switch. Old configs stored a bool; the
        // mode (Auto/On/Off) supersedes it and Auto is the default —
        // it settles the question from the stream itself.
        imageWriter->setAutoFeedMode(
            static_cast<pom2::ImageWriter::AutoFeed>(
                std::clamp(settings->getInt("imagewriter_autolf_mode",
                    static_cast<int>(pom2::ImageWriter::AutoFeed::Auto)),
                    0, static_cast<int>(
                           pom2::ImageWriter::AutoFeed::Count) - 1)));
        // POM2_TRACE_PRINTER=1 (or =<path>) opens the printer trace
        // before anything can print, so a printout that goes wrong
        // during boot is captured too.
        // A path: read from the wide environment (Utf8Path.h).
        if (const std::string t = pom2::envUtf8("POM2_TRACE_PRINTER"); !t.empty()) {
            if (t != "0") {
                const std::string path =
                    t == "1"
                        ? pom2::utf8(pom2::userDataDir() / "printouts" /
                           "imagewriter_trace.log")
                        : t;
                std::string err;
                if (imageWriter->startTrace(path, err))
                    pom2::log().info("ImageWriter", "Tracing to " + path);
                else
                    pom2::log().warn("ImageWriter", err);
            }
        }
        printerBackPressure =
            settings->getBool("imagewriter_backpressure", false);
        imageWriter->setRibbon(
            static_cast<pom2::ImageWriter::Ribbon>(
                std::clamp(settings->getInt("imagewriter_ribbon", 0), 0,
                           static_cast<int>(
                               pom2::ImageWriter::Ribbon::Count) - 1)));
        int spd = settings->getInt(
            "imagewriter_speed",
            static_cast<int>(pom2::ImageWriter::Speed::Draft));
        // Up to v1.3.1, 2 was "Near letter quality (45 cps)": a flat rate for
        // every job. Since the rate follows the font the printer is using
        // (ImageWriter::byteCost), 2 is "Slow motion", and keeping it would
        // print a program's own NLQ at 8 cps. Migrated once to real speed.
        if (!settings->getBool("imagewriter_speed_by_font", false) && spd == 2)
            spd = static_cast<int>(pom2::ImageWriter::Speed::Draft);
        if (spd >= 0 && spd < static_cast<int>(
                            pom2::ImageWriter::Speed::Count))
            imageWriter->setSpeed(
                static_cast<pom2::ImageWriter::Speed>(spd));
        imageWriter->setDip(pom2::ImageWriterDip::fromBits(   // ImageWriterDip.h
            settings->getInt("imagewriter_dip_sw1", pom2::ImageWriterDip::kFactorySw1),
            settings->getInt("imagewriter_dip_sw2", pom2::ImageWriterDip::kFactorySw2)));
        imageWriter->setFormFollowsPaper(settings->getBool("imagewriter_form_follows_paper", true));
        // Round dots unless the user asked for the old square cells.
        imageWriter->setDotShape(settings->getInt("imagewriter_dot_shape", 0) == 1
                                     ? pom2::ImageWriter::DotShape::Square
                                     : pom2::ImageWriter::DotShape::Round);
        // Fanfold with no end unless the user chose otherwise (2026-12-09):
        // what every earlier POM2 printed on.
        {
            const int kind = settings->getInt("imagewriter_paper_kind", 0);
            imageWriter->setPaperKind(
                kind == 1 ? pom2::ImageWriter::PaperKind::CutSheet
                          : pom2::ImageWriter::PaperKind::Fanfold,
                settings->getInt("imagewriter_paper_stack", 0));
        }
        imageWriter->resetPrinterHard();   // the printer powers up on its switches
        // From here on the CPU thread drives the mechanism, on the
        // machine's time (PrinterMechanism.h): every later touch of the
        // ImageWriter takes the printer's lock.
        printerCoordinator_->attachPrinter(*imageWriter, *controller);
        printerCoordinator_->mechanism()->setSound(printerSound.get());
        printerCoordinator_->mechanism()->setBackPressure(printerBackPressure);
        // "Make the Apple II wait": the panel offers it for every card that
        // honours the printer's handshake (ImageWriter::CableView), not only
        // the Grappler+ the window's per-frame host info knows about.
        imageWriterPanel->setHandshakeControl(
            [this] { return printerBackPressure; },
            [this](bool v) {
                printerBackPressure = v;
                if (auto* m = printerCoordinator_->mechanism()) m->setBackPressure(v);
            });
    }
}

void MainWindow::finishPrinterAtQuit()
{
    // What the printer still holds goes to the history before it dies with
    // the window: at Draft speed the guest is done minutes before the head
    // is, and a LIST with no form feed leaves its sheet on the platen —
    // neither reached printouts/history on quit (bug hunt 2026-11-18). The
    // LaserWriter's jobs are not waited for: that is an external interpreter.
    if (imageWriter && printerHistory && printerHistory->isOpen()) {
        pumpImageWriter();
        if (auto* mech = printerCoordinator_->mechanism()) {
            {
                // Deselected, the printer refuses the byte a card still holds.
                auto lk = mech->lock();
                imageWriter->selectWithPaper();
            }
            {
                auto st = controller->lockState();
                mech->advanceTo(st.memory(), true);   // the cards' last bytes
            }
            {
                auto lk = mech->lock();
                if (imageWriter->modelProfile().lineage != pom2::IwLineage::PostScript) {
                    imageWriter->printHeldBuffer([this] {
                        archiveNewPrinterPages();
                        commitPrinterArchive();   // its queue is bounded too
                    });
                    if (!imageWriter->platenBlank()) imageWriter->formFeed();
                }
                archiveNewPrinterPages();
            }
            commitPrinterArchive();
        }
    }
    // The controller outlives this window's members; it must not drive a
    // printer that is about to go (PrinterCoordinator's destructor would too).
    printerCoordinator_->detachPrinter();
}

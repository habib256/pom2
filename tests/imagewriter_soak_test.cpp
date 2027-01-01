// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// imagewriter_soak — the ImageWriter's stability check. One long
// generated job — tens of pages of numbered lines mixed with every command
// class: fonts (draft / correspondence / NLQ), pitches, bold, scripts,
// MouseText, colour bit images, reverse feeds, CTRL-X, DC1 / DC3 with switch
// A-5, ESC c, form feeds — fed through every path a printout takes: straight
// into the printer, a Grappler+, a Super Serial Card with and without the
// real handshake, and a //c printer port; at instant speed and at real speed
// in the machine's time, the latter cut into slices at host pacing x1 and x8.
//
// Invariants, read back through the printer's glyph tap (no OCR):
//   * every numbered line is present exactly once and in order, and nothing
//     a CTRL-X cancelled or a DC3 dropped is;
//   * the sheet count is the job's form feeds;
//   * no byte is lost but those the model drops (between DC3 and DC1);
//   * after the closing ESC c the state is TR Table A-2's;
//   * x1 and x8 host pacing give the same pages, at the same machine cycle
//     (the host-pacing law).
// The paper (ImageWriter_Paper.cpp) has its own job: one-inch labels, ESC v,
// reverse feeds across perforations, a 20-inch form, ESC H 0000 — on endless
// fanfold, a two-sheet stack and cut sheets, the harness loading paper and
// pressing SELECT whenever the Error light comes on. Every numbered line must
// come back once, in order, and every path must print the same sheets.
// The address sanitizer pass is the SOAK_DIRECT_ONLY build of this file (see
// docs/dev/printer-imagewriter.md § ImageWriter printer: where it sits and who feeds it): the card paths need the whole core.

#include "ImageWriter.h"
#ifndef SOAK_DIRECT_ONLY
#include "EmulationController.h"
#include "GrapplerCard.h"
#include "PrinterCoordinator.h"
#include "PrinterMechanism.h"
#include "SlotBus.h"
#include "SuperSerialCard.h"
#endif

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using pom2::ImageWriter;

namespace {

struct Job {
    std::vector<uint8_t> bytes;
    int lines = 0;            // numbered lines L00001 … L<lines>
    int pages = 0;            // form feeds
    size_t dropped = 0;       // bytes a DC3 makes the printer drop (DC1 included)
};

void add(Job& j, const std::string& s) { j.bytes.insert(j.bytes.end(), s.begin(), s.end()); }

Job makeJob(int pages, int linesPerPage, bool softSelect)
{
    const std::string E = "\x1B";
    Job j;
    int n = 0;
    for (int p = 0; p < pages; ++p) {
        if (p % 3 == 2) add(j, E + "c");                       // a new job, same sheet
        for (int l = 0; l < linesPerPage; ++l) {
            char tok[16];
            std::snprintf(tok, sizeof tok, "L%05d", ++n);
            const std::string t = tok;
            switch (n % 8) {
            case 0: add(j, t + " the quick brown fox"); break;
            case 1: add(j, E + "a0" + t + " correspondence" + E + "a1"); break;
            case 2: add(j, E + "!" + t + " bold" + E + "\""); break;
            case 3: add(j, t + E + "x2" + E + "z" + E + "y1" + E + "z script"); break;
            case 4: add(j, t + " " + E + "&@ABC" + E + "$ mouse"); break;
            case 5: add(j, E + "N" + t + " pica" + E + "E"); break;
            case 6: add(j, "XCANCELX\x18" + t + " after a cancel"); break;
            case 7: add(j, E + "a2" + t + " near letter quality" + E + "a1"); break;
            }
            add(j, "\r\n");
            if (l % 10 == 9) {                                  // reverse feed and back
                add(j, E + "r\n\n" + E + "F0700*\r" + E + "f\n\n");
            }
            if (l % 12 == 11) {                                 // colour bit image, 3 passes
                add(j, E + "T16");
                for (int k : { 1, 3, 2 }) {
                    add(j, E + "K" + std::to_string(k) + E + "G0100");
                    for (int c = 0; c < 100; ++c)
                        j.bytes.push_back(static_cast<uint8_t>(((c / 10 + k) & 1) ? 0xF0 : 0x8F));
                    add(j, "\r");
                }
                add(j, E + "K0\n" + E + "A");
            }
            if (softSelect && l == 5) {                         // A-5 open, DC3, dropped, DC1
                add(j, E + "Z\x10");
                j.bytes.push_back(0);
                add(j, "\x13");
                const std::string gone = "XDROPX\r\n";
                add(j, gone + "\x11");
                j.dropped += gone.size() + 1;
                add(j, E + "D\x10");
                j.bytes.push_back(0);
            }
        }
        add(j, "\x0C");
        ++j.pages;
    }
    add(j, E + "c");                                            // state: Table A-2
    j.lines = n;
    return j;
}

/// The paper's own job: forms that are not the sheet, and the head going back
/// across a perforation. Sheets are not predicted here: every path must print
/// the ones the reference path did.
Job makePaperJob()
{
    const std::string E = "\x1B";
    Job j;
    int n = 0;
    auto line = [&](const std::string& tail) {
        char tok[16];
        std::snprintf(tok, sizeof tok, "L%05d", ++n);
        add(j, std::string(tok) + tail + "\r\n");
    };
    add(j, E + "H0144");                                      // one-inch labels (TR p. 61)
    for (int k = 0; k < 14; ++k) { line(" label"); add(j, "\x0C"); }
    add(j, E + "H1584\n\n\n" + E + "v");                      // 11 in, TOF half an inch down
    for (int k = 0; k < 160; ++k) {
        line(k % 3 ? " fanfold" : E + "a2 nlq" + E + "a1");
        if (k % 25 == 24)                                     // back up three lines and down
            add(j, E + "r\n\n\n" + E + "F0500*\r" + E + "f\n\n\n");
    }
    add(j, "\x0C" + E + "H2880");                              // a 20-inch form
    for (int k = 0; k < 12; ++k) line(" long form");
    add(j, "\x0C" + E + "H0000");                              // ignored
    line(" after ESC H 0000");
    add(j, "\x0C" + E + "c");
    j.lines = n;
    return j;
}

/// The numbered lines as printed, in page order (sheet, then Y), and whether
/// any cancelled / dropped text reached the paper.
std::vector<int> readBack(const std::vector<ImageWriter::GlyphRecord>& tap, bool& junk)
{
    std::vector<ImageWriter::GlyphRecord> g(tap);
    std::stable_sort(g.begin(), g.end(), [](const auto& a, const auto& b) {
        if (a.sheet != b.sheet) return a.sheet < b.sheet;
        if (std::fabs(a.y - b.y) > 1e-6) return a.y < b.y;
        return a.x < b.x;
    });
    std::vector<int> out;
    junk = false;
    size_t i = 0;
    while (i < g.size()) {
        std::string row;
        const size_t s = g[i].sheet;
        const double y = g[i].y;
        while (i < g.size() && g[i].sheet == s && std::fabs(g[i].y - y) <= 1e-6)
            row.push_back(static_cast<char>(g[i++].ch & 0x7F));
        if (row.find("XCANCELX") != std::string::npos ||
            row.find("XDROPX") != std::string::npos) junk = true;
        for (size_t k = 0; k + 6 <= row.size(); ++k) {
            if (row[k] != 'L') continue;
            bool digits = true;
            for (size_t d = 1; d <= 5; ++d) digits = digits && row[k + d] >= '0' && row[k + d] <= '9';
            if (digits) { out.push_back(std::stoi(row.substr(k + 1, 5))); k += 5; }
        }
    }
    return out;
}

struct Result {
    std::vector<int> lines;
    bool junk = false;
    size_t sheets = 0;
    uint64_t bytes = 0;
    uint64_t pageHash = 0;
    uint64_t doneAtCycle = 0;
    uint64_t waits = 0;       // polls the card answered "not ready"
};

uint64_t hashPages(const ImageWriter& iw)
{
    uint64_t h = 1469598103934665603ull;
    for (size_t p = 0; p < iw.completedPageCount(); ++p)
        for (uint8_t v : iw.completedPage(p).pix) h = (h ^ v) * 1099511628211ull;
    return h;
}

/// Every numbered line once, in order, nothing cancelled; every byte taken.
void checkLines(const Job& job, const Result& r, const char* what)
{
    bool ok = !r.junk && r.lines.size() == static_cast<size_t>(job.lines);
    for (size_t i = 0; ok && i < r.lines.size(); ++i) ok = r.lines[i] == static_cast<int>(i + 1);
    if (!ok) std::printf("    %s: %zu lines read back (want %d), junk=%d\n",
                         what, r.lines.size(), job.lines, r.junk);
    assert(ok && "every numbered line once, in order");
    if (r.bytes != job.bytes.size())
        std::printf("    %s: %llu bytes received (want %zu)\n", what,
                    static_cast<unsigned long long>(r.bytes), job.bytes.size());
    assert(r.bytes == job.bytes.size() && "no byte lost at paper out");
}

void checkInvariants(const Job& job, const Result& r, const char* what)
{
    bool ok = !r.junk && r.lines.size() == static_cast<size_t>(job.lines);
    for (size_t i = 0; ok && i < r.lines.size(); ++i) ok = r.lines[i] == static_cast<int>(i + 1);
    if (!ok) std::printf("    %s: %zu lines read back (want %d), junk=%d\n",
                         what, r.lines.size(), job.lines, r.junk);
    assert(ok && "every numbered line once, in order, nothing cancelled or dropped");
    if (r.sheets != static_cast<size_t>(job.pages))
        std::printf("    %s: %zu sheets (want %d)\n", what, r.sheets, job.pages);
    assert(r.sheets == static_cast<size_t>(job.pages) && "one sheet per form feed");
    if (r.bytes != job.bytes.size() - job.dropped)
        std::printf("    %s: %llu bytes received (want %zu)\n", what,
                    static_cast<unsigned long long>(r.bytes), job.bytes.size() - job.dropped);
    assert(r.bytes == job.bytes.size() - job.dropped && "no byte lost but the DC3's");
}

void checkTableA2(const ImageWriter& iw)
{
    // [B] TR Table A-2: after ESC c — draft font, the DIP pitch (12 cpi from
    // the factory), six lines an inch, every style off, black ribbon band.
    const auto st = iw.status();
    assert(iw.quality() == ImageWriter::Quality::Draft);
    assert(std::fabs(st.cpi - 12.0) < 1e-9);
    assert(std::fabs(st.lineSpacing - 1.0 / 6.0) < 1e-9);
    assert(st.styleText == "normal");
    assert(std::string(st.colorName) == "black");
    assert(std::fabs(st.headX - ImageWriter::kHomeX) < 1e-9);
    assert(iw.selected() && !iw.softDeselected() && iw.guestA8() == -1);
}

// ── Straight into the printer ───────────────────────────────────────────
Result runDirectInstant(const Job& job)
{
    ImageWriter iw(72, ImageWriter::PaperSize::Letter);
    std::vector<ImageWriter::GlyphRecord> tap;
    iw.setGlyphTap(&tap);
    iw.printBytes(job.bytes.data(), job.bytes.size());
    Result r;
    r.lines = readBack(tap, r.junk);
    r.sheets = iw.sheetsEjected();
    r.bytes = iw.bytesReceived();
    r.pageHash = hashPages(iw);
    checkTableA2(iw);
    return r;
}

struct Paper {
    ImageWriter::PaperKind kind = ImageWriter::PaperKind::Fanfold;
    int stack = 0;                    // 0 = endless
};

/// The user at the printer: the Error light is on, so paper goes in and
/// SELECT is pressed ([B] Owner's Manual p. 41). Returns whether it did.
bool tendPaper(ImageWriter& iw, int& loads)
{
    if (!iw.paperOut()) return false;
    iw.loadPaper();
    iw.setOnline(true);
    ++loads;
    return true;
}

/// Real speed in machine cycles, advanced in slices of `slice` cycles.
Result runDirectPaced(const Job& job, uint64_t slice, Paper paper = {},
                      ImageWriter::Speed speed = ImageWriter::Speed::Draft, int* loads = nullptr)
{
    ImageWriter iw(72, ImageWriter::PaperSize::Letter);
    std::vector<ImageWriter::GlyphRecord> tap;
    iw.setGlyphTap(&tap);
    iw.setSpeed(speed);
    iw.setPaperKind(paper.kind, paper.stack);
    iw.queueBytes(job.bytes.data(), job.bytes.size());
    uint64_t cycles = 0;
    int tended = 0;
    while (iw.busy()) { iw.advance(slice); cycles += slice; tendPaper(iw, tended); }
    if (loads) *loads = tended;
    Result r;
    r.lines = readBack(tap, r.junk);
    r.sheets = iw.sheetsEjected();
    r.bytes = iw.bytesReceived();
    r.pageHash = hashPages(iw);
    r.doneAtCycle = cycles;
    checkTableA2(iw);
    return r;
}

#ifndef SOAK_DIRECT_ONLY
// ── Through a card, the guest simulated: it sends a byte whenever the card
// says the printer can take one, and otherwise lets the machine run. Slice
// ends (the CPU thread's MachineTimeDevice::advanceTo) every `slice` cycles.
enum class Path { Grappler, SscFree, SscHandshake, IIcHandshake };

Result runCard(const Job& job, Path path, ImageWriter::Speed speed, uint64_t slice,
               Paper paper = {})
{
    EmulationController controller;
    pom2::PrinterCoordinator cable;
    ImageWriter iw(72, ImageWriter::PaperSize::Letter);
    std::vector<ImageWriter::GlyphRecord> tap;
    iw.setGlyphTap(&tap);
    iw.setSpeed(speed);
    iw.setPaperKind(paper.kind, paper.stack);
    int tended = 0;
    const bool grappler = path == Path::Grappler;
    const bool handshake = path != Path::SscFree;
    {
        auto st = controller.lockState();
        if (grappler) {
            st.memory().slotBus().plug(1, std::make_unique<GrapplerCard>(1));
        } else {
            auto ssc = std::make_unique<SuperSerialCard>(1);
            ssc->setBuiltInPort(path == Path::IIcHandshake);
            ssc->setPrinterTap(true);
            st.memory().slotBus().plug(1, std::move(ssc));
        }
    }
    cable.attachPrinter(iw, controller);
    cable.mechanism()->setBackPressure(handshake);
    uint64_t now = 0, nextSlice = slice, waits = 0;
    auto run = [&](pom2::StateAccess& st, uint64_t n) {
        st.memory().advanceCycles(static_cast<int>(n));
        now += n;
        if (now >= nextSlice) {
            cable.mechanism()->advanceTo(st.memory(), true);
            nextSlice += slice;
            auto lk = cable.mechanism()->lock();
            tendPaper(iw, tended);
        }
    };
    {
        auto st = controller.lockState();
        auto* card = st.memory().slotBus().peripheral(1);
        if (!grappler) card->deviceSelectWrite(0xA, 0x0B);   // the 6551's DTR on
        const uint8_t ready = grappler ? 0x01 : (path == Path::IIcHandshake ? 0x20 : 0x60);
        for (size_t i = 0; i < job.bytes.size(); ) {
            const uint8_t s = card->deviceSelectRead(grappler ? 0x0 : 0x9);
            const bool go = grappler ? (s & ready) != 0 : (s & ready) == 0;
            if (go) {
                card->deviceSelectWrite(grappler ? 0x0 : 0x8, job.bytes[i++]);
                run(st, 12);                                  // the firmware's own cycles
            } else {
                run(st, 200);                                 // the wait loop
                ++waits;
            }
        }
        // Then the machine runs until the printer has printed it all.
        for (int guard = 0; guard < 4000000; ++guard) {
            bool busy;
            {
                auto lk = cable.mechanism()->lock();
                busy = iw.busy();
            }
            if (!busy) break;
            run(st, 2000);
            cable.mechanism()->advanceTo(st.memory(), true);
            auto lk = cable.mechanism()->lock();
            tendPaper(iw, tended);
        }
    }
    Result r;
    {
        auto lk = cable.mechanism()->lock();
        assert(!iw.busy());
        r.lines = readBack(tap, r.junk);
        r.sheets = iw.sheetsEjected();
        r.bytes = iw.bytesReceived();
        r.pageHash = hashPages(iw);
        checkTableA2(iw);
    }
    r.doneAtCycle = now;
    r.waits = waits;
    cable.detachPrinter();
    return r;
}
#endif

} // namespace

int main()
{
    std::printf("ImageWriter soak\n");
    const Job big = makeJob(30, 34, true);         // instant: tens of pages
    const Job paced = makeJob(4, 30, true);        // real speed, machine time
    const Job pacedHs = makeJob(4, 30, false);     // DC3 under DTR would hold the guest for good
    std::printf("  job: %d pages, %d numbered lines, %zu bytes\n",
                big.pages, big.lines, big.bytes.size());

    const Result d = runDirectInstant(big);
    checkInvariants(big, d, "direct, instant");
    std::printf("  ok: direct, instant\n");

    const Result p1 = runDirectPaced(paced, 17030);
    const Result p8 = runDirectPaced(paced, 8 * 17030);
    checkInvariants(paced, p1, "direct, real speed x1");
    checkInvariants(paced, p8, "direct, real speed x8");
    assert(p1.pageHash == p8.pageHash && "x1 and x8 print the same pages");
    // The machine finishes at the same instant within one slice of each.
    assert(p8.doneAtCycle >= p1.doneAtCycle && p8.doneAtCycle - p1.doneAtCycle < 8 * 17030);
    std::printf("  ok: direct, real speed, x1 = x8 (%.1f s of machine time)\n",
                p1.doneAtCycle / 1022727.0);

#ifndef SOAK_DIRECT_ONLY
    using S = ImageWriter::Speed;
    const Result g = runCard(big, Path::Grappler, S::Instant, 17030);
    checkInvariants(big, g, "Grappler+, instant");
    assert(g.pageHash == d.pageHash && "the card path prints what the direct one does");
    const Result sf = runCard(big, Path::SscFree, S::Instant, 17030);
    checkInvariants(big, sf, "SSC, instant");
    assert(sf.pageHash == d.pageHash);
    std::printf("  ok: Grappler+ and SSC at instant speed print the direct pages\n");

    const Result sh1 = runCard(pacedHs, Path::SscHandshake, S::Draft, 17030);
    const Result sh8 = runCard(pacedHs, Path::SscHandshake, S::Draft, 8 * 17030);
    checkInvariants(pacedHs, sh1, "SSC + DTR, x1");
    checkInvariants(pacedHs, sh8, "SSC + DTR, x8");
    assert(sh1.pageHash == sh8.pageHash && sh1.doneAtCycle == sh8.doneAtCycle &&
           "the handshake is the same at host pacing x1 and x8");
    const Result ic = runCard(pacedHs, Path::IIcHandshake, S::Draft, 17030);
    checkInvariants(pacedHs, ic, "//c port + DTR");
    assert(ic.pageHash == sh1.pageHash && ic.doneAtCycle == sh1.doneAtCycle);
    assert(sh1.waits > 0 && ic.waits > 0 && "the printer's DTR really held the guest");
    const Result gh = runCard(paced, Path::Grappler, S::Draft, 17030);
    checkInvariants(paced, gh, "Grappler+ + ACK");
    assert(gh.waits > 0 && "the Grappler+'s ACK really held the guest");
    assert(gh.pageHash == p1.pageHash);
    const Result sp = runCard(paced, Path::SscFree, S::Draft, 8 * 17030);
    checkInvariants(paced, sp, "SSC, real speed, no handshake");
    assert(sp.pageHash == p1.pageHash);
    std::printf("  ok: SSC / //c with DTR, Grappler+ with ACK, real speed, x1 = x8 "
                "(%.1f s of machine time, the guest held %llu polls)\n",
                sh1.doneAtCycle / 1022727.0, static_cast<unsigned long long>(sh1.waits));
#endif
    // ── The paper: forms that are not the sheet, three kinds of paper ──
    {
        using K = ImageWriter::PaperKind;
        const Job pj = makePaperJob();
        const Paper endless{ K::Fanfold, 0 }, stack{ K::Fanfold, 2 }, cut{ K::CutSheet, 0 };
        int loads = 0;
        const Result ref = runDirectPaced(pj, 17030, endless, ImageWriter::Speed::Instant, &loads);
        checkLines(pj, ref, "paper, fanfold");
        assert(loads == 0 && ref.sheets >= 3);
        const Result refx8 = runDirectPaced(pj, 8 * 17030, endless);
        checkLines(pj, refx8, "paper, fanfold, real speed x8");
        assert(refx8.pageHash == ref.pageHash && refx8.sheets == ref.sheets);

        const Result st = runDirectPaced(pj, 17030, stack, ImageWriter::Speed::Instant, &loads);
        checkLines(pj, st, "paper, two-sheet stacks");
        assert(loads >= 1 && "the stack ran out and was reloaded");
        const Result cs = runDirectPaced(pj, 17030, cut, ImageWriter::Speed::Draft, &loads);
        checkLines(pj, cs, "paper, cut sheets");
        assert(loads >= static_cast<int>(cs.sheets) - 1 && "a sheet loaded for every page");
        std::printf("  ok: paper — labels, ESC v, reverse feeds across perforations, a "
                    "20-in form: %zu fanfold sheets, %zu cut sheets (%d loads)\n",
                    ref.sheets, cs.sheets, loads);
#ifndef SOAK_DIRECT_ONLY
        const Result pg = runCard(pj, Path::Grappler, ImageWriter::Speed::Draft, 17030, endless);
        checkLines(pj, pg, "paper, Grappler+");
        assert(pg.pageHash == ref.pageHash && pg.sheets == ref.sheets);
        const Result gc = runCard(pj, Path::Grappler, ImageWriter::Speed::Draft, 17030, cut);
        checkLines(pj, gc, "paper, Grappler+ + ACK, cut sheets");
        assert(gc.pageHash == cs.pageHash && gc.sheets == cs.sheets &&
               "BUSY held the guest while the paper was out");
        const Result sc = runCard(pj, Path::SscHandshake, ImageWriter::Speed::Draft,
                                  8 * 17030, cut);
        checkLines(pj, sc, "paper, SSC + DTR, cut sheets");
        assert(sc.pageHash == cs.pageHash && sc.sheets == cs.sheets &&
               "DTR held the guest while the paper was out");
        std::printf("  ok: paper through the Grappler+ and the SSC, the guest held at paper out\n");
#endif
    }
    std::printf("PASS\n");
    return 0;
}

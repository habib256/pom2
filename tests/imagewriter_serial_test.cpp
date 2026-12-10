// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// imagewriter_serial — the ImageWriter II's side of the serial cable, through
// a Super Serial Card and a //c printer port: the DTR busy / ready thresholds
// and XON / XOFF of [B] ImageWriter II Technical Reference p. 193, the DTR
// landing on DCD + DSR (Table E-3 p. 189), and the `ESC ?` answer "IW10C"
// (p. 89) plus the CR the ROM ends it with ([C] IW II ROM $2198, iw2analysis
// @ d05862c0) delivered to the 6551 one character time apart.

#include "EmulationController.h"
#include "GrapplerCard.h"
#include "ImageWriter.h"
#include "ImageWriterSerialLink.h"
#include "PrinterCoordinator.h"
#include "PrinterMechanism.h"
#include "SlotBus.h"
#include "SuperSerialCard.h"
#include "SuperSerialTransport.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using pom2::ImageWriter;
using pom2::ImageWriterSerialLink;

namespace {

constexpr uint8_t kStatusDcd = 0x20, kStatusDsr = 0x40, kStatusRdrf = 0x08;

// The pure link: thresholds and characters, no card.
void testLinkThresholds()
{
    ImageWriterSerialLink l;
    std::vector<uint8_t> out;
    l.update(2048, true, out);
    assert(l.dtr && out.empty());
    l.update(30, true, out);  assert(l.dtr && "30 free is not yet 'less than 30'");
    l.update(29, true, out);  assert(!l.dtr && "busy below 30 free");
    l.update(99, true, out);  assert(!l.dtr && "still busy below 100 free");
    l.update(100, true, out); assert(l.dtr && "ready again at 100 free");
    l.update(500, false, out); assert(!l.dtr && "deselected drops DTR");
    assert(out.empty() && "the hardware handshake sends no characters");

    ImageWriterSerialLink x;
    x.protocol = ImageWriterSerialLink::Protocol::XonXoff;
    x.update(2048, true, out);                       // power-on: XON
    assert(out == std::vector<uint8_t>{ 0x11 } && x.dtr);
    out.clear();
    x.update(266, true, out); assert(out.empty());
    x.update(265, true, out); assert(out == std::vector<uint8_t>{ 0x13 });
    out.clear();
    x.update(100, true, out); assert(out.empty() && "one XOFF, not one per look");
    x.update(336, true, out); assert(out.empty());
    x.update(337, true, out); assert(out == std::vector<uint8_t>{ 0x11 });
    out.clear();
    x.update(2048, false, out); assert(out == std::vector<uint8_t>{ 0x13 } && x.dtr &&
                                       "deselect sends XOFF; DTR stays true");
    out.clear();
    x.update(2048, true, out);  assert(out == std::vector<uint8_t>{ 0x11 });

    // [C] IW II ROM $2198-$219D: a CR closes the string; the NUL after it
    // only stops the sender.
    assert(ImageWriterSerialLink::identification(true, false) == "IW10C\r");
    assert(ImageWriterSerialLink::identification(false, false) == "IW10\r");
    assert(ImageWriterSerialLink::identification(true, true) == "IW10CF\r");
    std::printf("  ok: DTR 30/100, XON/XOFF 266/337, ID string\n");
}

void testIdFromTheParser()
{
    ImageWriter iw;
    const uint8_t q[] = { 0x1B, '?' };
    iw.printBytes(q, 2);
    std::vector<uint8_t> out;
    iw.takeReplies(out);
    assert(std::string(out.begin(), out.end()) == "IW10C\r");
    iw.setRibbon(ImageWriter::Ribbon::Black);
    iw.printBytes(q, 2);
    out.clear(); iw.takeReplies(out);
    assert(std::string(out.begin(), out.end()) == "IW10\r");
    ImageWriter dmp;
    dmp.setModel(pom2::IwModel::AppleDMP);
    dmp.printBytes(q, 2);
    out.clear(); dmp.takeReplies(out);
    assert(out.empty() && "ESC ? is an ImageWriter II command");
    std::printf("  ok: ESC ? answers IW10 / IW10C, then CR\n");
}

struct Rig {
    EmulationController controller;
    pom2::PrinterCoordinator cable;
    ImageWriter printer{72, ImageWriter::PaperSize::Letter};

    explicit Rig(bool builtIn)
    {
        {
            auto st = controller.lockState();
            auto ssc = std::make_unique<SuperSerialCard>(1);
            ssc->setBuiltInPort(builtIn);
            ssc->setPrinterTap(true);
            st.memory().slotBus().plug(1, std::move(ssc));
        }
        printer.setSpeed(ImageWriter::Speed::Draft);
        cable.attachPrinter(printer, controller);
        cable.mechanism()->setBackPressure(true);
        auto st = controller.lockState();
        card(st)->deviceSelectWrite(0xA, 0x0B);   // DTR on: the transmitter runs
        card(st)->deviceSelectWrite(0xB, 0x1E);   // 9600 baud, 8 data bits
    }
    ~Rig() { cable.detachPrinter(); }

    SuperSerialCard* card(pom2::StateAccess& st)
    {
        return dynamic_cast<SuperSerialCard*>(st.memory().slotBus().peripheral(1));
    }
    void send(const std::vector<uint8_t>& bytes)
    {
        auto st = controller.lockState();
        for (uint8_t b : bytes) card(st)->deviceSelectWrite(0x8, b);
    }
    uint8_t status()
    {
        auto st = controller.lockState();
        return card(st)->deviceSelectRead(0x9);
    }
    void printQueued()
    {
        auto lk = cable.mechanism()->lock();
        printer.flushPending();
    }
};

void testHardwareHandshakeOnTheCard(bool builtIn)
{
    Rig r(builtIn);
    const uint8_t lines = builtIn ? kStatusDcd : (kStatusDcd | kStatusDsr);
    assert((r.status() & lines) == 0 && "an idle printer is ready");
    r.send(std::vector<uint8_t>(2018, 'A'));          // 30 free: still ready
    assert((r.status() & lines) == 0);
    r.send({ 'A' });                                  // 29 free: busy
    assert((r.status() & lines) == lines && "DTR false shows as DCD/DSR inactive");
    // A program that never reads the lines goes on sending; nothing is lost.
    r.send(std::vector<uint8_t>(100, 'B'));
    r.printQueued();
    assert((r.status() & lines) == 0 && "an empty buffer is ready again");
    assert(r.printer.bytesReceived() == 2119);
    std::printf("  ok: DTR on %s, at TR p. 193's thresholds\n",
                builtIn ? "the //c port's DCD" : "the SSC's DCD + DSR");
}

void testHandshakeOffIsAsBefore()
{
    Rig r(false);
    r.cable.mechanism()->setBackPressure(false);
    r.send(std::vector<uint8_t>(5000, 'C'));
    assert((r.status() & (kStatusDcd | kStatusDsr)) == 0 &&
           "without the real handshake the lines never drop");
    std::printf("  ok: the handshake off leaves the lines up\n");
}

void testXonXoffDownTheLine()
{
    Rig r(false);
    {
        auto lk = r.cable.mechanism()->lock();
        r.printer.setSerialProtocol(ImageWriterSerialLink::Protocol::XonXoff);
    }
    std::vector<uint8_t> rx;
    auto drainRx = [&]() {
        auto st = r.controller.lockState();
        auto* c = r.card(st);
        for (int i = 0; i < 200; ++i) {
            c->advanceCycles(200);
            if (c->deviceSelectRead(0x9) & kStatusRdrf) rx.push_back(c->deviceSelectRead(0x8));
        }
    };
    r.send({ 'x' });                                  // first look: power-on XON
    drainRx();
    assert(rx == std::vector<uint8_t>{ 0x11 });
    rx.clear();
    r.send(std::vector<uint8_t>(1800, 'y'));          // 247 free
    assert((r.status() & (kStatusDcd | kStatusDsr)) == 0 && "XON/XOFF keeps DTR true");
    drainRx();
    assert(rx == std::vector<uint8_t>{ 0x13 } && "XOFF below 266 free");
    rx.clear();
    r.printQueued();
    r.status();
    drainRx();
    assert(rx == std::vector<uint8_t>{ 0x11 } && "XON at 337 free");
    std::printf("  ok: XON / XOFF reach the 6551's receiver\n");
}

void testIdentificationOnTheLine()
{
    Rig r(false);
    r.send({ 0x1B, '?' });
    r.printQueued();
    r.status();                                       // the answer leaves now
    std::string got;
    auto st = r.controller.lockState();
    auto* c = r.card(st);
    assert(c->pendingPrinterReply() == 6);
    // 9600 baud = 960 characters a second: at 1 022 727 Hz that is ~1065
    // cycles a character. 500 cycles in, nothing has arrived yet.
    c->advanceCycles(500);
    assert(!(c->deviceSelectRead(0x9) & kStatusRdrf) && "not before one character time");
    for (int i = 0; i < 40 && got.size() < 6; ++i) {
        c->advanceCycles(500);
        if (c->deviceSelectRead(0x9) & kStatusRdrf)
            got.push_back(static_cast<char>(c->deviceSelectRead(0x8)));
    }
    assert(got == "IW10C\r");
    std::printf("  ok: ESC ? answers \"IW10C\" + CR up the line at its rate\n");
}

// The reviewers' two Applesoft streams (hunt 2026-12-09), byte for byte as
// they reached the printer: `PRINT E$;"D";CHR$(6);CHR$(0);` (French) then
// `PRINT E$;"Z";CHR$(7);CHR$(0);` (American) through an SSC — CR-only lines —
// and the ESC D one through the //c port — CR LF lines. Bit 7 rides on every
// byte, so the pattern bytes $86 / $87 also close / open switch A-8.
const std::vector<uint8_t> kStreamZ = {
    0x8d,0xdd,0xd2,0xd5,0xce,0x8d,0xcc,0xc9,0xce,0xc5,0xa0,0xc1,0xa0,0xc2,0xc5,0xc6,
    0xcf,0xd2,0xc5,0x8d,0x9b,0xc4,0x86,0x80,0xc6,0xd2,0xc5,0xce,0xc3,0xc8,0xba,0xa0,
    0xa3,0xa0,0xc0,0xa0,0xdb,0xa0,0xdd,0xa0,0xfb,0xa0,0xfd,0x8d,0x9b,0xda,0x87,0x80,
    0xcc,0xc9,0xce,0xc5,0xa0,0xc2,0xa0,0xc1,0xcd,0xc5,0xd2,0xc9,0xc3,0xc1,0xce,0xa0,
    0xc1,0xc7,0xc1,0xc9,0xce,0x8d,0xcc,0xc9,0xce,0xc5,0xa0,0xc3,0x8d,0xcc,0xc9,0xce,
    0xc5,0xa0,0xc4,0x8d,0xcc,0xc9,0xce,0xc5,0xa0,0xc6,0x8d,0x8d,0xdd,0xd0,0xd2,0xa3,
    0xb0,0x8d };
const std::vector<uint8_t> kStreamD = {
    0x8d,0x8a,0x8d,0x8a,0xdd,0xd2,0xd5,0xce,0x8d,0x8a,0xcc,0xc9,0xce,0xc5,0xa0,0xc1,
    0xa0,0xc2,0xc5,0xc6,0xcf,0xd2,0xc5,0x8d,0x8a,0x9b,0xc4,0x86,0x80,0xc6,0xd2,0xc5,
    0xce,0xc3,0xc8,0xba,0xa0,0xa3,0xa0,0xc0,0xa0,0xdb,0xa0,0xdd,0xa0,0xfb,0xa0,0xfd,
    0x8d,0x8a,0xcc,0xc9,0xce,0xc5,0xa0,0xc2,0x8d,0x8a,0xcc,0xc9,0xce,0xc5,0xa0,0xc3,
    0x8d,0x8a,0xcc,0xc9,0xce,0xc5,0xa0,0xc4,0x8d,0x8a,0x8d,0x8a,0xdd,0xd0,0xd2,0xa3,
    0xb0,0x8d,0x8a };

int crs(const std::vector<uint8_t>& v, size_t from, size_t to)
{
    return static_cast<int>(std::count(v.begin() + from, v.begin() + to, uint8_t{0x8d}));
}

// Lines fed (head Y in sixths of an inch) after `stream`, the line-feed
// setting `mode` chosen first, through the SSC / //c port (bit 7 kept) or a
// Grappler+ whose S1:1 strips it.
double linesFed(const std::vector<uint8_t>& stream, ImageWriter::AutoFeed mode,
                bool builtIn, bool grappler)
{
    EmulationController controller;
    pom2::PrinterCoordinator cable;
    ImageWriter printer(72, ImageWriter::PaperSize::Letter);
    printer.setSpeed(ImageWriter::Speed::Instant);
    printer.setAutoFeedMode(mode);
    {
        auto st = controller.lockState();
        if (grappler) {
            auto g = std::make_unique<GrapplerCard>(1);
            g->setMsbSoftwareControl(false);              // S1:1 open: bit 7 dropped
            st.memory().slotBus().plug(1, std::move(g));
        } else {
            auto ssc = std::make_unique<SuperSerialCard>(1);
            ssc->setBuiltInPort(builtIn);
            ssc->setPrinterTap(true);
            st.memory().slotBus().plug(1, std::move(ssc));
        }
    }
    cable.attachPrinter(printer, controller);
    {
        auto st = controller.lockState();
        auto* p = st.memory().slotBus().peripheral(1);
        if (!grappler) p->deviceSelectWrite(0xA, 0x0B);
        for (uint8_t b : stream) p->deviceSelectWrite(grappler ? 0x0 : 0x8, b);
    }
    double y = 0;
    {
        auto lk = cable.mechanism()->lock();
        printer.flushPending();
        y = printer.status().headY * 6.0;
    }
    cable.detachPrinter();
    return y;
}

// Owner's decision (2026-12-09): in Auto the host keeps deciding the feed —
// the guest's A-8 is recorded, not obeyed; with the setting On / Off (the
// user in the DIP switch's place) the guest's A-8 acts as on the real
// printer ([B] TR Table 5-15, and p. 32 for Applesoft).
void testGuestA8Decision()
{
    using AF = ImageWriter::AutoFeed;
    auto near = [](double a, int b) { return std::fabs(a - b) < 1e-6; };
    const int zAll = crs(kStreamZ, 0, kStreamZ.size());
    const int zBefore = crs(kStreamZ, 0, 44);         // up to ESC Z
    const int dAll = crs(kStreamD, 0, kStreamD.size());
    const int dBefore = crs(kStreamD, 0, 25);         // up to ESC D
    // 1. Auto, ESC Z through the SSC: every line still fed (was: overprint).
    assert(near(linesFed(kStreamZ, AF::Auto, false, false), zAll));
    // 2. Auto, ESC D through the //c port, CR LF lines: single spacing.
    assert(near(linesFed(kStreamD, AF::Auto, true, false), dAll));
    // 3. Off (the user's switch), ESC D: from there on CR feeds AND the LF
    //    feeds — the real printer's double spacing.
    assert(near(linesFed(kStreamD, AF::Off, true, false),
                dBefore + 2 * (dAll - dBefore)));
    // 4. On, ESC Z: from there on CR only — the lines overprint.
    assert(near(linesFed(kStreamZ, AF::On, false, false), zBefore));
    // Through a bit-7-stripping Grappler+ the pattern bytes carry no A-8.
    assert(near(linesFed(kStreamZ, AF::On, false, true), zAll));
    assert(near(linesFed(kStreamD, AF::Off, false, true), dAll));
    // Recorded in Auto, so the panel can say so; a panel choice clears it.
    ImageWriter iw;
    iw.printBytes(kStreamZ.data(), 48);
    assert(iw.guestA8() == 0 && iw.autoFeedActive());
    iw.setAutoFeedMode(AF::On);
    assert(iw.guestA8() == -1);
    std::printf("  ok: guest A-8 obeyed only with the switch set by the user\n");
}

// Finding 32 (hunt 2026-12-09, already in v1.3.1): after POM2's ADTPro
// server ran on the printer port, PR#1 never reached the ImageWriter again —
// the server's start turned the tap off, cabled a null modem and selected
// communications mode, and its stop put back only the transport. The card
// now restores its printer side when the server's transport leaves.
struct FakeTransport : pom2::SuperSerialTransport {
    explicit FakeTransport(bool server) : server_(server) {}
    bool start(uint16_t) override { return true; }
    void stop() override {}
    bool isListening() const override { return false; }
    uint16_t port() const override { return 0; }
    bool isVsDrive() const override { return server_; }
    bool server_;
};

void testServerHandsThePortBack()
{
    SuperSerialCard ssc(1);
    ssc.setMode(SuperSerialCard::Mode::Printer);
    ssc.setPrinterTap(true);
    ssc.setTransport(std::make_unique<FakeTransport>(true));      // the server starts
    ssc.setPrinterTap(false);                                      // as the window does
    ssc.setCable(SuperSerialCard::Cable::NullModem);
    ssc.setMode(SuperSerialCard::Mode::Communications);
    ssc.setTransport(std::make_unique<FakeTransport>(false));     // …and stops
    assert(ssc.printerTap() && "the printer tap is back");
    assert(ssc.cable() == SuperSerialCard::Cable::Auto);
    assert(ssc.mode() == SuperSerialCard::Mode::Printer);
    // A plain transport change never touches the printer side.
    ssc.setPrinterTap(false);
    ssc.setTransport(std::make_unique<FakeTransport>(false));
    assert(!ssc.printerTap());
    std::printf("  ok: the ADTPro server hands the printer port back\n");
}

} // namespace

int main()
{
    std::printf("ImageWriter II serial cable\n");
    testLinkThresholds();
    testIdFromTheParser();
    testHardwareHandshakeOnTheCard(false);
    testHardwareHandshakeOnTheCard(true);
    testHandshakeOffIsAsBefore();
    testXonXoffDownTheLine();
    testIdentificationOnTheLine();
    testGuestA8Decision();
    testServerHandsThePortBack();
    std::printf("PASS\n");
    return 0;
}

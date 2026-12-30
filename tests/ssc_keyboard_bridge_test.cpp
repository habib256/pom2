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

// Super Serial Card — the telnet CONSOLE seam, and two 6551 receiver rules
// the ACIA suite does not reach. Four defects found by the 2026-09-09 I/O
// bug hunt, each pinned here.
//
//  1. The telnet -> keyboard bridge must deliver CONTROL bytes. The sink in
//     MainWindow_SlotConfig.cpp / pom2_headless.cpp used Memory::pasteText,
//     whose filter drops everything below $20 except CR and HT — a CLIPBOARD
//     policy. A terminal is the opposite case, and through that filter a
//     telnet user could type but never interrupt (Ctrl-C), correct ($08, the
//     Apple II's own left-arrow) or escape ($1B). Memory::pasteKeyStream is
//     the terminal entry point; it keeps the FIFO, the cap and the ][/][+
//     case-fold, and drops nothing.
//
//  2. ENTER must land as ONE carriage return once the peer negotiates telnet
//     BINARY. BINARY switches off the card's own NVT filter (that is the
//     point of BINARY — the ACIA stays 8-bit clean), so the CR LF reaches the
//     sink intact; with a per-call CR state the LF became a second CR and
//     every line was submitted twice. pasteKeyStream's CR state is a member.
//
//  3. A new telnet client must not be answered with the PREVIOUS client's
//     unread typing. A real 6551 has a one-byte RDR: bytes the guest never
//     read are gone when the carrier drops. POM2's 4 KB host ring kept them.
//
//  4. RDR is a LATCH. MAME `mos6551.cpp::read_rdr()` clears the status bits
//     and then `return m_rdr;` — reading $C0n8 twice yields the same byte.
//     POM2 returned $00 on the second read, i.e. a NUL the peer never sent.

#include "Memory.h"
#include "SocketUtil.h"
#include "HayesModem.h"
#include "SuperSerialTransport.h"
#include "SuperSerialTcpTransport.h"
#include <thread>
#include "SuperSerialCard.h"
#include "SuperSerialKeyboard.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <limits>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

constexpr uint8_t kRdrAddr = 0x8;   // $C0n8

// The production wiring.
void wireKeyboardSink(SuperSerialCard& ssc, Memory& mem) { pom2::wireTelnetKeyboard(ssc, mem); }

// The keyboard's copy waits this long for the guest to read the card.
void letTypedBytesThrough(SuperSerialCard& ssc)
{
    ssc.advanceCycles(SuperSerialCard::kTypedDelayCycles);
}

// Push a chunk the way the TCP worker does: text filter, then deliver.
void feedTelnet(SuperSerialCard& ssc, std::vector<uint8_t> chunk)
{
    const size_t n = ssc.processTransportTextRx(chunk.data(), chunk.size());
    ssc.deliverTransportBytes(chunk.data(), n, /*textMode=*/true);
}

// The Monitor's KEYIN idiom: poll $C000, take the byte, ack at $C010.
std::string drainKeyboard(Memory& mem, int polls)
{
    std::string got;
    for (int i = 0; i < polls; ++i) {
        const uint8_t v = mem.memRead(0xC000);
        if (v & 0x80) {
            got.push_back(static_cast<char>(v & 0x7F));
            mem.memRead(0xC010);
        }
    }
    return got;
}

// ── 1 : control bytes reach $C000 ─────────────────────────────────────────
void testControlBytesReachTheKeyboard()
{
    Memory mem;
    mem.setIIEMode(true);
    SuperSerialCard ssc(2);
    wireKeyboardSink(ssc, mem);
    ssc.onTransportConnected();

    // What a telnet client sends for:  A Ctrl-C B <left-arrow> C ESC [ Ctrl-D
    // Ctrl-X ENTER.  ENTER is CR LF on the wire (RFC 854).
    feedTelnet(ssc, { 'A', 0x03, 'B', 0x08, 'C', 0x1B, '[', 0x04, 0x18,
                      '\r', '\n' });

    const std::string expected = "A\x03" "B\x08" "C\x1B[\x04\x18\r";
    assert(drainKeyboard(mem, 64).empty());      // not yet: the card first
    letTypedBytesThrough(ssc);
    assert(drainKeyboard(mem, 64) == expected);

    // The ring keeps them for a program that opens the card later.
    std::string acia;
    while (ssc.rxQueueDepth())
        acia.push_back(static_cast<char>(ssc.deviceSelectRead(kRdrAddr)));
    assert(acia == expected);
}

// Apple's firmware reads the card, then the keyboard: once each byte
// ([B] SSC manual p. 55), not twice.
void testAByteReadFromTheCardIsNotTyped()
{
    Memory mem;
    mem.setIIEMode(false);                       // the ][ types capitals
    SuperSerialCard ssc(2);
    wireKeyboardSink(ssc, mem);
    ssc.onTransportConnected();

    feedTelnet(ssc, { 'a' });                    // read at once
    assert(ssc.deviceSelectRead(kRdrAddr) == 'a');
    letTypedBytesThrough(ssc);
    assert(drainKeyboard(mem, 8).empty());

    feedTelnet(ssc, { 'b', 'c', '\r', '\n', 'd' });   // typed, then read from the card
    letTypedBytesThrough(ssc);
    assert(ssc.deviceSelectRead(kRdrAddr) == 'b');
    assert(ssc.deviceSelectRead(kRdrAddr) == 'c');
    assert(drainKeyboard(mem, 8) == "\rD");

    // The user's own paste in front of it is not touched.
    mem.pasteText("X", 1);
    feedTelnet(ssc, { 'e' });
    letTypedBytesThrough(ssc);
    while (ssc.rxQueueDepth()) ssc.deviceSelectRead(kRdrAddr);
    assert(drainKeyboard(mem, 8)[0] == 'X');
}

// The user's paste may begin with the very character the card typed: only the
// card's own copy is taken back (bug hunt 2026-12-30: `PRINT 1` lost its P).
void testAPasteKeepsItsFirstLetter()
{
    Memory mem;
    mem.setIIEMode(true);
    SuperSerialCard ssc(2);
    wireKeyboardSink(ssc, mem);
    ssc.onTransportConnected();
    feedTelnet(ssc, { 'P' });
    letTypedBytesThrough(ssc);
    assert(drainKeyboard(mem, 4) == "P");        // the keyboard's copy, taken
    mem.pasteText("PRINT 1", 7);
    assert(ssc.deviceSelectRead(kRdrAddr) == 'P');   // then the card's
    assert(drainKeyboard(mem, 32) == "PRINT 1");
}

// `IN#2` turns DTR on. What the keyboard typed before that is not received
// again ([B] SSC manual 1981 p. 54): every earlier line used to run twice.
void testDtrDropsWhatWasTyped()
{
    Memory mem;
    mem.setIIEMode(true);
    SuperSerialCard ssc(2);
    wireKeyboardSink(ssc, mem);
    ssc.onTransportConnected();
    feedTelnet(ssc, { 'R', 'U', 'N', '\r', '\n' });
    letTypedBytesThrough(ssc);
    assert(drainKeyboard(mem, 16) == "RUN\r");
    feedTelnet(ssc, { 'Z' });                    // not typed yet: the card's
    ssc.deviceSelectWrite(0xA, 0x0B);            // DTR on
    assert(ssc.rxQueueDepth() == 1);
    assert(ssc.deviceSelectRead(kRdrAddr) == 'Z');
}

// ── 2 : ENTER is one CR, with and without telnet BINARY ───────────────────
void testEnterIsOneCarriageReturn()
{
    for (bool binary : { false, true }) {
        Memory mem;
        mem.setIIEMode(true);
        SuperSerialCard ssc(2);
        wireKeyboardSink(ssc, mem);
        ssc.onTransportConnected();

        if (binary) {
            // `telnet -8`: the peer offers and requests BINARY both ways.
            feedTelnet(ssc, { 0xFF, 0xFB, 0x00,     // IAC WILL BINARY
                              0xFF, 0xFD, 0x00 });  // IAC DO   BINARY
        }
        feedTelnet(ssc, { 'R', 'U', 'N', '\r', '\n' });
        letTypedBytesThrough(ssc);

        // Exactly one CR, whichever mode the peer negotiated.
        assert(drainKeyboard(mem, 64) == "RUN\r");
    }
}

// A CR LF split across two recv() chunks must still collapse — the sink is
// fed one byte at a time, so this is the same state, exercised end to end.
void testSplitCrLfCollapses()
{
    Memory mem;
    mem.setIIEMode(true);
    SuperSerialCard ssc(2);
    wireKeyboardSink(ssc, mem);
    ssc.onTransportConnected();
    feedTelnet(ssc, { 0xFF, 0xFB, 0x00, 0xFF, 0xFD, 0x00 });   // BINARY
    feedTelnet(ssc, { 'H', 'I', '\r' });
    feedTelnet(ssc, { '\n', 'X' });
    letTypedBytesThrough(ssc);
    assert(drainKeyboard(mem, 64) == "HI\rX");
}

// ── 3 : a reconnect does not deliver the dead peer's bytes ────────────────
void testReconnectDropsUnreadRx()
{
    SuperSerialCard ssc(2);
    ssc.onTransportConnected();
    const uint8_t stale[] = { 'O', 'L', 'D' };
    ssc.deliverRxBytes(stale, sizeof stale);
    assert(ssc.rxQueueDepth() == 3);

    ssc.onTransportDisconnected();      // the peer hangs up, bytes unread
    ssc.onTransportConnected();         // a different peer dials in
    assert(ssc.rxQueueDepth() == 0);

    // The TX ring is deliberately NOT cleared: those bytes are the guest's,
    // and it has already been told they went out (TDRE is pinned high).
    SuperSerialCard tx(2);
    tx.deviceSelectWrite(0xA, 0x01);    // DTR on
    tx.deviceSelectWrite(0x8, 'Z');     // guest writes with nobody connected
    assert(tx.txQueueDepth() == 1);
    tx.onTransportConnected();
    assert(tx.txQueueDepth() == 1);
}

// ── 4 : RDR is a latch (MAME mos6551.cpp read_rdr) ────────────────────────
void testRdrIsALatch()
{
    SuperSerialCard ssc(2);
    ssc.onTransportConnected();
    const uint8_t one[] = { 0x5A };
    ssc.deliverRxBytes(one, 1);

    assert(ssc.deviceSelectRead(kRdrAddr) == 0x5A);
    assert(ssc.rxQueueDepth() == 0);
    // Re-reading an empty receiver hands back the same byte, not $00.
    assert(ssc.deviceSelectRead(kRdrAddr) == 0x5A);
    assert(ssc.deviceSelectRead(kRdrAddr) == 0x5A);

    // A fresh byte replaces it.
    const uint8_t two[] = { 0x41 };
    ssc.deliverRxBytes(two, 1);
    assert(ssc.deviceSelectRead(kRdrAddr) == 0x41);
    assert(ssc.deviceSelectRead(kRdrAddr) == 0x41);

    // A hardware reset clears the register.
    ssc.onReset();
    assert(ssc.deviceSelectRead(kRdrAddr) == 0x00);
}

// A clipboard paste keeps its filter — the fix must not widen pasteText.
void testClipboardPasteStillFilters()
{
    Memory mem;
    mem.setIIEMode(true);
    const char clip[] = { 'A', 0x03, 'B', 0x1B, 'C' };
    mem.pasteText(clip, sizeof clip);
    assert(drainKeyboard(mem, 32) == "ABC");
}

}  // namespace

// ── Hayes modem: the escape guard runs on the MACHINE's time ──────────────
// (bug hunt 2026-12-16). The guard used the host's steady_clock at drain
// time: under MAX the escape was never recognised, across a pause a false
// one was. Every time here is the machine's (SuperSerialCard::lineSeconds).
namespace hayes {
struct Rig {
    pom2::HayesModem modem;
    std::string replies, sent;
    int dials = 0, hangs = 0;
    void feed(char c, double at, bool carrier = true)
    {
        modem.feed(uint8_t(c), at, 23, carrier, [&](const std::string& r) { replies += r; },
                   [&] { ++dials; return false; }, [&] { ++hangs; },
                   [&](uint8_t b) { sent.push_back(char(b)); });
    }
    void command(const std::string& text, double at = 0.0)
    {
        for (char c : text + "\r") feed(c, at, false);
    }
    void tick(double now, double next = std::numeric_limits<double>::infinity())
    {
        modem.tick(now, next, [&](const std::string& r) { replies += r; },
                   [&](uint8_t b) { sent.push_back(char(b)); });
    }
};
} // namespace hayes

// [B] Smartmodem 300 Hardware Reference: what an init string may hold.
static void testHayesOrdinaryCommands()
{
    using hayes::Rig;
    const std::string ok = "\r\nOK\r\n", error = "\r\nERROR\r\n";
    for (const char* line : { "ATM0", "ATM1L2", "ATH1", "ATH2", "ATC1", "ATF1", "ATT", "ATP", "ATX", "ATS0=0M1T" }) {
        Rig r; r.modem.echo = false;
        r.command(line);
        assert(r.replies == ok);
    }
    for (const char* line : { "ATC2", "ATX5", "ATS13=1", "ATJ" }) {
        Rig r; r.modem.echo = false;
        r.command(line);
        assert(r.replies == error);
    }
    {   // A speaker command before the dial no longer stops the line.
        Rig r; r.command("ATS0=0M1DT1");
        assert(r.dials == 1);
        for (char c : std::string("A/")) r.feed(c, 0.0, false);   // no return needed
        assert(r.dials == 2);
        r.replies.clear();
        r.command("ATE0");                                        // the A/ did not stay in the line
        assert(r.replies.find("OK") != std::string::npos);
    }
    {   // What follows Z on its line is dropped.
        Rig r; r.command("ATZE0");
        assert(r.modem.echo && r.hangs == 1);
        r.replies.clear();
        for (char c : std::string("A/")) r.feed(c, 0.0, false);   // Z cleared the line
        assert(r.hangs == 1);
    }
    {   // Z answers BEFORE it initializes: V0 and Q1 still rule its OK.
        Rig r; r.modem.echo = false;
        r.command("ATV0"); r.replies.clear();
        r.command("ATZ");
        assert(r.replies == "0\r");
        r.modem.echo = false;
        r.command("ATQ1"); r.replies.clear();
        r.command("ATZ");
        assert(r.replies.empty());
    }
    {   // A/ repeats the last AT line, never a refused one.
        Rig r; r.modem.echo = false;
        r.command("ATS7=9"); r.command("HELLO"); r.replies.clear();
        for (char c : std::string("A/")) r.feed(c, 0.0, false);
        assert(r.replies == ok);
        std::string longLine = "AT";
        for (int i = 0; i < 64; ++i) longLine += "S7=9";
        r.command((longLine + "S7=77S0=1ATH").c_str()); r.replies.clear();
        for (char c : std::string("A/")) r.feed(c, 0.0, false);
        assert(r.modem.s[7] == 9);
    }
    {   // S points, ? and = act on what it points at.
        Rig r; r.modem.echo = false;
        r.command("ATS7"); r.command("AT?"); r.command("AT=8"); r.command("ATS7?"); r.command("ATS10?");
        assert(r.replies == ok + "\r\n030\r\n" + ok + ok + "\r\n008\r\n" + ok + "\r\n007\r\n" + ok);
    }
}

static void testHayesGuardIsMachineTime()
{
    using hayes::Rig;
    {   // A guarded escape: the three characters are HELD (patent 4,549,302
        // claims 4-5), and the OK comes one guard after the third.
        Rig r; r.modem.data = true;
        r.feed('x', 10.0);
        r.feed('+', 11.1); r.feed('+', 11.2); r.feed('+', 11.3);
        r.tick(12.2);
        assert(r.modem.data && r.replies.empty());
        r.tick(12.3);
        assert(!r.modem.data && r.replies == "\r\nOK\r\n" && r.sent == "x");
    }
    {   // Data inside the trailing guard: the "+++" was data after all, and
        // goes to the line in order.
        Rig r; r.modem.data = true;
        r.feed('x', 10.0);
        r.feed('+', 11.1); r.feed('+', 11.2); r.feed('+', 11.3);
        r.feed('y', 11.8);
        r.tick(20.0);
        assert(r.modem.data && r.replies.empty() && r.sent == "x+++y");
    }
    {   // A byte still in the ring (`next`) cancels the guard even when the
        // worker drains it late — the machine ran ahead of the host.
        Rig r; r.modem.data = true;
        r.feed('x', 10.0);
        r.feed('+', 11.1); r.feed('+', 11.2); r.feed('+', 11.3);
        r.tick(15.0, 11.8);
        assert(r.modem.data && r.replies.empty());
    }
    {   // "+++" in one burst after data (a paused machine, a slow host): no
        // leading guard in the GUEST's time, so no escape whatever the host
        // clock does. The host-clock version escaped here.
        Rig r; r.modem.data = true;
        r.feed('x', 10.0);
        r.feed('+', 10.0001); r.feed('+', 10.0002); r.feed('+', 10.0003);
        r.tick(1e6);
        assert(r.modem.data && r.replies.empty() && r.sent == "x+++");
    }
    {   // A lone "+" after a pause (a BBS's "+ for the next page"): once the
        // guard runs out with no second one the escape has failed, and the
        // character goes to the line. It was held until the guest's next
        // byte (bug hunt 2026-12-16, pass 4).
        Rig r; r.modem.data = true;
        r.feed('x', 10.0);
        r.feed('+', 11.5);
        r.tick(12.0);
        assert(r.sent == "x");                    // inside the guard: held
        r.tick(12.6);
        assert(r.modem.data && r.replies.empty() && r.sent == "x+");
    }
    {   // Two, then three more after a guard: the two go out, and the next
        // three are a sequence of their own (they follow a guard).
        Rig r; r.modem.data = true;
        r.feed('x', 10.0);
        r.feed('+', 11.1); r.feed('+', 11.2);
        r.feed('+', 12.5); r.feed('+', 12.6); r.feed('+', 12.7);
        r.tick(13.8);
        assert(!r.modem.data && r.sent == "x++" && r.replies == "\r\nOK\r\n");
    }
}

static void testHayesRegistersAndResults()
{
    using hayes::Rig;
    {   // S12 in fiftieths: S12=10 is a 200 ms guard (Hayes 44-012 § D.6.1).
        Rig r;
        r.command("ATS12=10S0=0");
        assert(r.replies.find("\r\nOK\r\n") != std::string::npos);
        r.replies.clear();
        r.command("ATS12?");
        assert(r.replies.find("\r\n010\r\n") != std::string::npos);
        r.modem.data = true;
        r.feed('x', 5.0);
        r.feed('+', 5.25); r.feed('+', 5.3); r.feed('+', 5.35);
        r.replies.clear();
        r.tick(5.56);
        assert(!r.modem.data && r.replies == "\r\nOK\r\n");
    }
    {   // S2 above 127 disables the escape (reference p. 1-34).
        Rig r;
        r.command("ATS2=200");
        r.modem.data = true;
        r.feed('x', 1.0);
        r.feed('+', 3.0); r.feed('+', 3.1); r.feed('+', 3.2);
        r.tick(10.0);
        assert(r.modem.data && r.sent == "x+++");
    }
    {   // &F restores the factory profile; unknown register / value: ERROR.
        Rig r;
        r.command("ATS12=10&FE0");
        r.replies.clear();
        r.command("ATS12?");
        assert(r.replies.find("050") != std::string::npos);
        r.replies.clear();
        r.command("ATS13=1");
        assert(r.replies == "\r\nERROR\r\n");
        r.replies.clear();
        r.command("ATS7=256");
        assert(r.replies == "\r\nERROR\r\n");
    }
    {   // Q1: no result codes (echo stays); V0: numeric.
        Rig r;
        r.command("ATE0Q1");
        assert(r.replies == "AT" "E0Q1\r");   // echoed before E0 took effect
        r.replies.clear();
        r.command("ATH");
        assert(r.replies.empty());
        r.command("ATQ0V0");
        assert(r.replies == "0\r");
    }
    {   // ATO1 resumes a call that is still up, like ATO.
        Rig r;
        r.command("ATE0");
        r.replies.clear();
        for (char c : std::string("ATO1\r")) r.feed(c, 0.0, true);
        assert(r.modem.data && r.replies == "\r\nCONNECT\r\n" && r.dials == 0);
    }
}

#if POM2_HAS_SOCKETS
static void testHayesDestination()
{
    pom2::HayesModem modem("bbs.example.org");
    assert(modem.forceCarrier);            // &C0, the factory profile
    int calls = 0;
    auto command = [&](std::string line) {
        for (auto ch : line + "\r")
            modem.feed(ch, 0.0, 2323, false,
                       [](const std::string&) {}, [&] { ++calls; return false; },
                       [] {}, [](uint8_t) {});
    };
    command("ATDTlocalhost:2323");
    command("ATDTbbs.example.org:23");
    command("ATDTother.example.org:2323");
    command("ATO1");
    assert(calls == 0);
    command("ATDT Bbs.Example.Org:2323");
    command("ATDT1");
    assert(calls == 2);
    assert(!pom2::HayesModem("http://server").validHost());
    command("AT&C1");
    assert(!modem.forceCarrier);
    command("AT&F");
    assert(modem.forceCarrier);
}

// The dial fence: the GUEST places the call, so POM2's own listener ports
// on this host's loopback are refused unless uthernet_allow_loopback.
static void testHayesDialFence()
{
    using namespace pom2;
    auto v4 = [](uint32_t hostOrder) {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(hostOrder);
        return a;
    };
    const std::vector<uint16_t> own{ 6503, 6502 };
    const auto lo = v4(0x7F000001), lo2 = v4(0x7F0000FE), zero = v4(0), far = v4(0x0A000002);
    assert(!hayesMayDial(&lo, sizeof lo, 6503, own, false));
    assert(!hayesMayDial(&lo2, sizeof lo2, 6502, own, false));
    assert(!hayesMayDial(&zero, sizeof zero, 6503, own, false));
    assert(hayesMayDial(&far, sizeof far, 6503, own, false));    // not this host's loopback
    assert(hayesMayDial(&lo, sizeof lo, 2323, own, false));      // a BBS on this machine
    assert(hayesMayDial(&lo, sizeof lo, 6503, own, true));       // the opt-in
}

static void advanceMachine(SuperSerialCard& ssc, double seconds)
{
    // The CPU thread's advanceCycles, in slices, at the card's default clock.
    const int total = int(seconds * 1022727.0);
    for (int done = 0; done < total; done += 4096) ssc.advanceCycles(std::min(4096, total - done));
}

static void testHayes()
{
    using namespace pom2;
    ensureSocketStack();
    auto server=::socket(AF_INET,SOCK_STREAM,0);
    assert(isValidSocket(server));
    sockaddr_in local{};
    local.sin_family=AF_INET;
    local.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if (::bind(server,reinterpret_cast<sockaddr*>(&local),sizeof local)!=0) {
        closeHostSocketValue(server);
        std::puts("SKIP: Hayes case, no loopback port to bind");   // seen by check_ctest_skips.sh
        return;
    }
    socklen_c size=sizeof local;
    assert(!::getsockname(server,reinterpret_cast<sockaddr*>(&local),&size));
    assert(!::listen(server,1));
    SuperSerialCard ssc(2);
    ssc.setCable(SuperSerialCard::Cable::Modem);
    const auto port=ntohs(local.sin_port);
    auto type=[&](std::string text) {
        for (auto c:text) ssc.deviceSelectWrite(8,uint8_t(c));
    };
    std::string got;
    auto drain=[&] { while (ssc.rxQueueDepth()) got+=char(ssc.deviceSelectRead(8)); };
    // Only a hang reaches the bound.
    auto until=[](auto done) {
        const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        while (!done()) {
            if (std::chrono::steady_clock::now()>=end) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return true;
    };
    auto expect=[&](std::string text) {
        if (until([&] { drain(); return got.find(text)!=got.npos; })) { got.clear(); return; }
        std::fprintf(stderr,"Expected %s, got %s\n",text.c_str(),got.c_str());
        assert(false);
    };
    {   // The fence: our listener's port named as one of POM2's own.
        HayesDialFence fence;
        fence.ownPorts = { port };
        ssc.setTransport(makeSuperSerialTcpTransport(ssc,2,true,"127.0.0.1",fence));
        assert(ssc.startListening(port));
        // DCD is on before any command: Apple's firmware waits for it to send one.
        assert(until([&] { return ssc.inputLines().dcd; }));
        ssc.deviceSelectWrite(0xa,1);
        type("ATE0\r"); expect("OK");
        type("ATDT1\r"); expect("NO CARRIER");
        assert(waitSocket(server,SocketWait::Read,100)!=WaitResult::Ready);
        // AT&C1 as Applesoft prints it, bit 7 set, the return too: DCD follows the call.
        for (const char c : std::string("AT&C1\r")) ssc.deviceSelectWrite(8,uint8_t(c|0x80));
        expect("OK");
        assert(until([&] { return !ssc.inputLines().dcd; }));
        ssc.stopListening();
    }
    ssc.setTransport(makeSuperSerialTcpTransport(ssc,2,true));
    assert(ssc.startListening(port));
    ssc.deviceSelectWrite(0xa,1);
    type("ATE0\r"); expect("OK");
    type("ATDT other:23\r"); expect("NO CARRIER");
    type("ATDT 127.0.0.1:"+std::to_string(port)+"\r"); expect("CONNECT");
    assert(waitSocket(server,SocketWait::Read,30000)==WaitResult::Ready);
    auto peer=::accept(server,nullptr,nullptr);
    assert(isValidSocket(peer));
    uint8_t c='Q';
    assert(sendNoSignal(peer,&c,1)==1);
    expect("Q");
    type("X");
    assert(waitSocket(peer,SocketWait::Read,30000)==WaitResult::Ready);
    assert(recvSocket(peer,&c,1)==1 && c=='X');
    // The peer negotiates while the guest is idle: the card's telnet answer
    // goes out, and is not a byte the GUEST sent inside the guard.
    const uint8_t doSga[3] = { 0xFF, 0xFD, 0x03 };
    assert(sendNoSignal(peer,doSga,3)==3);
    uint8_t answer[3] = {};
    assert(waitSocket(peer,SocketWait::Read,30000)==WaitResult::Ready);
    assert(recvSocket(peer,answer,3)==3 && answer[0]==0xFF && answer[2]==0x03);
    // One second of MACHINE time, no host wait: what MAX looks like.
    advanceMachine(ssc,1.05);
    type("+++");
    // The host waits; the machine does not move: no OK.
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    drain();
    assert(got.find("OK")==got.npos);
    advanceMachine(ssc,1.05);
    expect("OK");
    // The held "+++" never reached the line.
    assert(waitSocket(peer,SocketWait::Read,50)!=WaitResult::Ready);
    type("ATH\r"); expect("OK");
    assert(!ssc.clientConnected());
    closeHostSocketValue(peer);
    type("ATX4&C0&D2\r"); expect("OK");
    type("ATDT1\r"); expect("CONNECT 1200");
    assert(waitSocket(server,SocketWait::Read,30000)==WaitResult::Ready);
    peer=::accept(server,nullptr,nullptr);
    assert(isValidSocket(peer));
    ssc.deviceSelectWrite(0xa,0);
    ssc.deviceSelectWrite(0xa,1);
    assert(waitSocket(peer,SocketWait::Read,30000)==WaitResult::Ready);
    assert(recvSocket(peer,&c,1)==0);
    expect("OK");                       // &D2's hang-up answers OK (Hayes 44-012 p. 1-18)
    closeHostSocketValue(peer);
    // Q1: no result code at all, the remote's hang-up included (its NO
    // CARRIER bypassed Q1 until the fourth pass of 2026-12-16).
    type("ATZ\r"); expect("OK");
    type("ATE0Q1\r");
    type("ATDT1\r");
    assert(waitSocket(server,SocketWait::Read,30000)==WaitResult::Ready);
    peer=::accept(server,nullptr,nullptr);
    assert(isValidSocket(peer));
    assert(until([&] { return ssc.clientConnected(); }));
    closeHostSocketValue(peer);
    assert(until([&] { return !ssc.clientConnected(); }));
    // Q1 rules ATZ's own OK, given before the initialization; the next line answers.
    type("ATZ\r");
    type("AT\r");
    assert(until([&] { drain(); return got.find("OK")!=got.npos; }));
    assert(got.find("NO CARRIER")==got.npos && got.find("CONNECT")==got.npos);
    got.clear();
    ssc.stopListening();
    closeHostSocketValue(server);
    std::puts("Hayes local BBS: OK");
}
#endif

int main()
{
    testHayesOrdinaryCommands();
    testHayesGuardIsMachineTime();
    testHayesRegistersAndResults();
#if POM2_HAS_SOCKETS
    testHayesDialFence();
    testHayesDestination();
    testHayes();
#endif
    testControlBytesReachTheKeyboard();
    testAByteReadFromTheCardIsNotTyped();
    testAPasteKeepsItsFirstLetter();
    testDtrDropsWhatWasTyped();
    testEnterIsOneCarriageReturn();
    testSplitCrLfCollapses();
    testReconnectDropsUnreadRx();
    testRdrIsALatch();
    testClipboardPasteStillFilters();
    std::printf("ssc_keyboard_bridge: OK\n");
    return 0;
}
